// Unit tests for pomodoro behavior not covered (or not checked closely
// enough) by toml-test: the event contract, error codes and positions,
// zero-copy strings, limits, and the table definition rules.

#include <pomodoro/pomodoro.hpp>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "tree.h"

static int failures = 0;
static int checks = 0;

#define EXPECT(cond)                                                   \
  do {                                                                 \
    ++checks;                                                          \
    if (!(cond)) {                                                     \
      ++failures;                                                      \
      fprintf(stderr, "%s:%d: EXPECT(%s) failed\n", __FILE__, __LINE__, \
              #cond);                                                  \
    }                                                                  \
  } while (0)

#define EXPECT_EQ(a, b)                                                 \
  do {                                                                  \
    ++checks;                                                           \
    auto&& a_ = (a);                                                    \
    auto&& b_ = (b);                                                    \
    if (!(a_ == b_)) {                                                  \
      ++failures;                                                       \
      fprintf(stderr, "%s:%d: EXPECT_EQ(%s, %s) failed\n", __FILE__,    \
              __LINE__, #a, #b);                                        \
      PrintMismatch(a_, b_);                                            \
    }                                                                   \
  } while (0)

template <typename A, typename B>
static void PrintMismatch(const A&, const B&) {}
static void PrintMismatch(const std::string& a, const std::string& b) {
  fprintf(stderr, "  actual:   %s\n  expected: %s\n", a.c_str(), b.c_str());
}
static void PrintMismatch(const std::string& a, const char* b) {
  PrintMismatch(a, std::string(b));
}

// Prints events one per line: "<place> <value>", where <place> is
// "#parent.key" or "#parent[index]", and tables and arrays print their id.
struct EventPrinter : pomodoro::BaseHandler {
  std::string out;

  void Where(const pomodoro::Place& p) {
    out += "#" + std::to_string(p.parent);
    if (p.in_array) {
      out += "[" + std::to_string(p.index) + "]";
    } else {
      out += ".";
      out.append(p.key);
    }
    out += " ";
  }
  bool OnTable(const pomodoro::Place& p, pomodoro::Id id) {
    Where(p);
    out += "{#" + std::to_string(id) + "}\n";
    return true;
  }
  bool OnArray(const pomodoro::Place& p, pomodoro::Id id) {
    Where(p);
    out += "[#" + std::to_string(id) + "]\n";
    return true;
  }
  bool OnString(const pomodoro::Place& p, std::string_view v) {
    Where(p);
    out += "\"";
    out.append(v);
    out += "\"\n";
    return true;
  }
  bool OnInteger(const pomodoro::Place& p, int64_t v) {
    Where(p);
    out += std::to_string(v) + "\n";
    return true;
  }
  bool OnFloat(const pomodoro::Place& p, double v) {
    Where(p);
    char buf[40];
    snprintf(buf, sizeof(buf), "%.17gf\n", v);
    out += buf;
    return true;
  }
  bool OnBool(const pomodoro::Place& p, bool v) {
    Where(p);
    out += v ? "true\n" : "false\n";
    return true;
  }
  bool OnDatetime(const pomodoro::Place& p, const pomodoro::Datetime& v) {
    Where(p);
    char buf[pomodoro::kMaxDatetimeLength];
    out.append(buf, pomodoro::FormatDatetime(v, buf));
    out += "\n";
    return true;
  }
};

static std::string Events(std::string_view input) {
  EventPrinter printer;
  pomodoro::Result r = pomodoro::Parse(input, printer);
  if (!r) {
    return "error " + std::to_string(r.line) + ":" +
           std::to_string(r.column) + " " + r.message;
  }
  return printer.out;
}

static pomodoro::Result ParseResult(std::string_view input) {
  pomodoro::BaseHandler handler;
  return pomodoro::Parse(input, handler);
}

static bool Valid(std::string_view input) { return bool(ParseResult(input)); }

static pomodoro::Error ErrorOf(std::string_view input) {
  return ParseResult(input).error;
}

// Parses to a tree and returns it as tagged JSON (or "error").
static std::string Json(std::string_view input) {
  tree::Document doc;
  tree::Builder builder(&doc);
  if (!pomodoro::Parse(input, builder)) return "error";
  std::string out;
  tree::AppendJson(&out, doc, 0);
  return out;
}

static void TestEvents() {
  EXPECT_EQ(Events(""), "");
  EXPECT_EQ(Events("a = 1\nb = 'x'\n"), "#0.a 1\n#0.b \"x\"\n");
  // Implicit tables, headers and dotted keys all create tables with ids in
  // creation order.
  EXPECT_EQ(Events("[a.b]\nc = 1\n[a]\nd.e = true\n"),
            "#0.a {#1}\n#1.b {#2}\n#2.c 1\n#1.d {#3}\n#3.e true\n");
  // Arrays of tables: the array, then one table per element.
  EXPECT_EQ(Events("[[p]]\nn = 1\n[[p]]\n[p.q]\n"),
            "#0.p [#1]\n#1[0] {#2}\n#2.n 1\n#1[1] {#3}\n#3.q {#4}\n");
  // Inline arrays and tables.
  EXPECT_EQ(Events("a = [1, [2], {x = 3}]"),
            "#0.a [#1]\n#1[0] 1\n#1[1] [#2]\n#2[0] 2\n#1[2] {#3}\n#3.x 3\n");
  EXPECT_EQ(Events("t = {a.b = 1, c = 2, a.d = 3}"),
            "#0.t {#1}\n#1.a {#2}\n#2.b 1\n#1.c 2\n#2.d 3\n");
  // Out-of-order tables go to the right parent.
  EXPECT_EQ(Events("[a.b]\n[x]\n[a.c]\nv = 1\n"),
            "#0.a {#1}\n#1.b {#2}\n#0.x {#3}\n#1.c {#4}\n#4.v 1\n");
}

static void TestEmptyAndQuotedKeys() {
  // "" is a key in the root; ''."A" is a key "A" in a table "".
  EXPECT_EQ(Json("\"\" = 1\n'' . \"\\u0041\" = 2"), "error");
  EXPECT_EQ(Json("\"\" = 1\n'x' . \"\\u0041\" = 2"),
            "{\"\":{\"type\":\"integer\",\"value\":\"1\"},"
            "\"x\":{\"A\":{\"type\":\"integer\",\"value\":\"2\"}}}");
  // Bare and quoted keys are the same key.
  EXPECT_EQ(ErrorOf("a = 1\n\"a\" = 2"), pomodoro::Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("a = 1\n'a' = 2"), pomodoro::Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("\"\\u0061\" = 1\na = 2"), pomodoro::Error::kDuplicateKey);
  // Keys that look like other things.
  EXPECT_EQ(Json("3.14 = 1\ntrue = 2\ninf = 3\n1979-05-27 = 4"),
            "{\"3\":{\"14\":{\"type\":\"integer\",\"value\":\"1\"}},"
            "\"true\":{\"type\":\"integer\",\"value\":\"2\"},"
            "\"inf\":{\"type\":\"integer\",\"value\":\"3\"},"
            "\"1979-05-27\":{\"type\":\"integer\",\"value\":\"4\"}}");
  EXPECT_EQ(ErrorOf("\"\"\"a\"\"\" = 1"), pomodoro::Error::kSyntax);
  EXPECT_EQ(ErrorOf("= 1"), pomodoro::Error::kSyntax);
  EXPECT_EQ(ErrorOf("a. = 1"), pomodoro::Error::kSyntax);
  EXPECT_EQ(ErrorOf(".a = 1"), pomodoro::Error::kSyntax);
  EXPECT_EQ(ErrorOf("a..b = 1"), pomodoro::Error::kSyntax);
  EXPECT(Valid("a . b\t.\tc = 1"));
  // Many escaped keys: the arena needs several blocks.
  std::string doc;
  for (int i = 0; i < 2000; ++i) {
    doc += "\"k\\u00e9" + std::to_string(i) + "\" = " + std::to_string(i) +
           "\n";
  }
  EXPECT(Valid(doc));
  doc += "\"k\\u00e9" "1999\" = 0\n";
  EXPECT_EQ(ErrorOf(doc), pomodoro::Error::kDuplicateKey);
  // A long escaped key.
  EXPECT(Valid("\"" + std::string(5000, 'x') + "\\n\" = 1"));
}

// The table rules from the specification (and the cases around them).
static void TestTableRules() {
  using pomodoro::Error;
  // Valid.
  EXPECT(Valid("fruit.apple.smooth = true\nfruit.orange = 2"));
  EXPECT(Valid("[x.y.z.w]\n[x]"));
  EXPECT(Valid("[a.b]\nc = 1\n[a]\nd = 2"));
  EXPECT(Valid("[fruit]\napple.color = 'red'\napple.taste.sweet = true\n"
               "[fruit.apple.texture]\nsmooth = true"));
  EXPECT(Valid("apple.type = 1\norange.type = 2\napple.skin = 3"));
  EXPECT(Valid("[[fruits]]\nname = 'apple'\n[fruits.physical]\n"
               "[[fruits.varieties]]\n[[fruits.varieties]]\n[[fruits]]\n"
               "[[fruits.varieties]]"));
  EXPECT(Valid("[a.b.c]\n[a]\nb.d = 1"));  // a.b was only implied
  EXPECT(Valid("a.b = 1\n[a.c]"));         // a sub-table of a dotted table
  EXPECT(Valid("[[a]]\nb.c = 1\n[[a]]\nb.c = 2"));
  // Invalid.
  EXPECT_EQ(ErrorOf("name = 'Tom'\nname = 'Pradyun'"), Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("fruit.apple = 1\nfruit.apple.smooth = true"),
            Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("[fruit]\napple = 'red'\n[fruit]"), Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("[fruit]\napple = 'red'\n[fruit.apple]"),
            Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("[fruit]\napple.color = 'red'\n[fruit.apple]"),
            Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("[fruit]\napple.taste.sweet = 1\n[fruit.apple.taste]"),
            Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("[product]\ntype = { name = 'Nail' }\ntype.edible = false"),
            Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("[product]\ntype.name = 'Nail'\ntype = { edible = false }"),
            Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("[fruit.physical]\n[[fruit]]"), Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("fruits = []\n[[fruits]]"), Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("[[fruits]]\n[[fruits.varieties]]\n[fruits.varieties]"),
            Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("[[fruits]]\n[fruits.physical]\n[[fruits.physical]]"),
            Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("a.b = 1\n[a]"), Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("[a.b.c]\nz = 9\n[a]\nb.c.t = 1"), Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("[a.b]\n[a]\nb.c = 1"), Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("a = {}\n[a]"), Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("a = {}\n[a.b]"), Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("a = {b = {}}\n[a.b.c]"), Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("a = [{}]\n[a.b]"), Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("a = 1\n[a.b]"), Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("[[a]]\n[a]"), Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("[a]\n[[a]]"), Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("[[a.b]]\n[a]\nb.c = 1"), Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("t = {a = 1, a = 2}"), Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("t = {a.b = 1, a = 2}"), Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("t = {a = {b = 1}, a.c = 2}"), Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("t = {a = [1], a.c = 2}"), Error::kDuplicateKey);
  EXPECT(Valid("t = {a.b = 1, a.c = 2}"));
  // The same key in different elements of an array of tables is fine; in
  // the same element it is not.
  EXPECT_EQ(ErrorOf("[[a]]\nx = 1\nx = 2"), Error::kDuplicateKey);
  EXPECT(Valid("[[a]]\nx = 1\n[[a]]\nx = 2"));
}

static void TestErrors() {
  using pomodoro::Error;
  pomodoro::Result r = ParseResult("a = 1\na = 2");
  EXPECT_EQ(r.error, Error::kDuplicateKey);
  EXPECT_EQ(r.line, 2u);
  EXPECT_EQ(r.column, 1u);
  EXPECT_EQ(std::string(r.message), "duplicate key");

  r = ParseResult("x = 1\ny = 'caf\xC3\xA9' z");
  EXPECT_EQ(r.error, Error::kSyntax);
  EXPECT_EQ(r.line, 2u);
  EXPECT_EQ(r.column, 12u);  // in code points

  r = ParseResult("a = \"\\q\"");
  EXPECT_EQ(r.error, Error::kSyntax);
  EXPECT_EQ(r.column, 6u);

  EXPECT_EQ(ErrorOf("a = 9223372036854775808"), Error::kInvalidValue);
  EXPECT_EQ(ErrorOf("a = 1979-02-29"), Error::kInvalidValue);
  EXPECT_EQ(ErrorOf("a = 24:00:00"), Error::kInvalidValue);
  EXPECT_EQ(ErrorOf("a = \"\\uD800\""), Error::kInvalidValue);
  EXPECT_EQ(ErrorOf("a = \"\\U00110000\""), Error::kInvalidValue);
  EXPECT_EQ(ErrorOf("a = 'x\x01'"), Error::kInvalidCharacter);
  EXPECT_EQ(ErrorOf("# \x7F"), Error::kInvalidCharacter);
  EXPECT_EQ(ErrorOf("a = 1\r"), Error::kInvalidCharacter);
  EXPECT_EQ(ErrorOf("a = 1\rb = 2"), Error::kInvalidCharacter);
  EXPECT_EQ(ErrorOf("a = '\xFF'"), Error::kInvalidEncoding);
  EXPECT_EQ(ErrorOf("a = '\xED\xA0\x80'"), Error::kInvalidEncoding);  // D800
  EXPECT_EQ(ErrorOf("a = '\xC0\x80'"), Error::kInvalidEncoding);  // overlong
  EXPECT_EQ(ErrorOf("a = '\xE2\x82'"), Error::kInvalidEncoding);  // truncated
  // An error in a long string is found by the input check.
  r = ParseResult("a = \"" + std::string(1000, 'x') + "\x01\"");
  EXPECT_EQ(r.error, Error::kInvalidCharacter);
  EXPECT_EQ(r.line, 1u);
  EXPECT_EQ(r.column, 1006u);
  // Control characters are found at every position of the 8-byte words.
  for (int i = 0; i < 16; ++i) {
    std::string s = "a = '" + std::string(static_cast<size_t>(i), 'x') +
                    "\x08" + "'";
    EXPECT_EQ(ErrorOf(s), Error::kInvalidCharacter);
    s = "a = '" + std::string(static_cast<size_t>(i), 'x') + "\t" + "'";
    EXPECT(Valid(s));
  }
  EXPECT_EQ(ErrorOf("a = 1 b = 2"), Error::kSyntax);
  EXPECT_EQ(ErrorOf("a ="), Error::kSyntax);
  EXPECT_EQ(ErrorOf("a = \"unterminated"), Error::kSyntax);
  EXPECT_EQ(ErrorOf("a = [1 2]"), Error::kSyntax);
  EXPECT_EQ(ErrorOf("a = { b = 1,, }"), Error::kSyntax);
  EXPECT_EQ(ErrorOf("a = [,]"), Error::kSyntax);
  EXPECT_EQ(ErrorOf("a = {,}"), Error::kSyntax);
  EXPECT_EQ(ErrorOf("[a"), Error::kSyntax);
  EXPECT_EQ(ErrorOf("[[a]"), Error::kSyntax);
  EXPECT_EQ(ErrorOf("[a]]"), Error::kSyntax);
  EXPECT_EQ(ErrorOf("[[a] ]"), Error::kSyntax);
  EXPECT_EQ(ErrorOf("[]"), Error::kSyntax);
  EXPECT_EQ(ErrorOf("a = { b = 1 } c = 2"), Error::kSyntax);
  EXPECT_EQ(ErrorOf("a = { b \n = 1 }"), Error::kSyntax);
}

static void TestStrings() {
  EXPECT_EQ(Events("a = \"tab\\there \\u00e9 \\U0001F600 \\\"q\\\"\""),
            "#0.a \"tab\there \xC3\xA9 \xF0\x9F\x98\x80 \"q\"\"\n");
  EXPECT_EQ(Events("a = \"\\x41\\e\\b\\f\\r\\\\\""), "#0.a \"A\x1B\b\f\r\\\"\n");
  EXPECT_EQ(Events("b = \"\"\"\none \\\n   two\"\"\""), "#0.b \"one two\"\n");
  EXPECT_EQ(Events("c = '''\nraw \\n\nline'''"), "#0.c \"raw \\n\nline\"\n");
  EXPECT_EQ(Events("d = \"\"\"\"\"quoted\"\"\"\"\""),
            "#0.d \"\"\"quoted\"\"\"\n");
  EXPECT_EQ(Events("e = \"#not a comment\""), "#0.e \"#not a comment\"\n");
  EXPECT_EQ(Events("f = ''''That,' she said'''"),
            "#0.f \"'That,' she said\"\n");
  // Multi-line: CRLF is normalized, the first line break is trimmed (also
  // CRLF), and a line ending backslash eats CRLF and blank lines.
  EXPECT_EQ(Events("a = \"\"\"\r\nx\r\ny\"\"\""), "#0.a \"x\ny\"\n");
  EXPECT_EQ(Events("a = '''\r\nx\r\ny'''"), "#0.a \"x\ny\"\n");
  EXPECT_EQ(Events("a = \"\"\"x\\  \r\n\r\n  \t y\"\"\""), "#0.a \"xy\"\n");
  EXPECT_EQ(Events("a = \"\"\"\"\"\""), "#0.a \"\"\n");
  EXPECT_EQ(Events("a = ''''''"), "#0.a \"\"\n");
  EXPECT_EQ(Events("a = \"\"\"\"\"\"\"\""), "#0.a \"\"\"\"\n");  // 8 quotes
  EXPECT_EQ(ErrorOf("a = \"\"\"\"\"\"\"\"\""), pomodoro::Error::kSyntax);
  EXPECT_EQ(ErrorOf("a = '''x''''''"), pomodoro::Error::kSyntax);
  EXPECT_EQ(ErrorOf("a = \"\"\"x\\ y\"\"\""), pomodoro::Error::kSyntax);
  EXPECT_EQ(ErrorOf("a = \"\"\"x"), pomodoro::Error::kSyntax);
  EXPECT_EQ(ErrorOf("a = \"\"\"x\\"), pomodoro::Error::kSyntax);
  EXPECT_EQ(ErrorOf("a = \"x\ny\""), pomodoro::Error::kSyntax);
  EXPECT_EQ(ErrorOf("a = 'x\ny'"), pomodoro::Error::kSyntax);
  EXPECT_EQ(ErrorOf("a = \"\\x4\""), pomodoro::Error::kSyntax);
  EXPECT_EQ(ErrorOf("a = \"\\u00\""), pomodoro::Error::kSyntax);
  EXPECT_EQ(ErrorOf("a = \"\\"), pomodoro::Error::kSyntax);
  // Long strings, with and without escapes, at every word alignment.
  const std::string long_text(1000, 'x');
  EXPECT_EQ(Json("a = \"" + long_text + "\\n" + long_text + "\""),
            "{\"a\":{\"type\":\"string\",\"value\":\"" + long_text + "\\u000a" +
                long_text + "\"}}");
  for (size_t i = 0; i < 20; ++i) {
    const std::string pad(i, 'p');
    EXPECT_EQ(Events("a = \"" + pad + "\""), "#0.a \"" + pad + "\"\n");
    EXPECT_EQ(Events("a = \"" + pad + "\\t\""), "#0.a \"" + pad + "\t\"\n");
    EXPECT_EQ(Events("a = '" + pad + "'"), "#0.a \"" + pad + "\"\n");
    EXPECT_EQ(Events("a = \"\"\"" + pad + "\"\"\""), "#0.a \"" + pad + "\"\n");
  }
}

// Strings and keys without escapes are slices of the input.
struct SliceChecker : pomodoro::BaseHandler {
  std::string_view input;
  int slices = 0, copies = 0, key_slices = 0;
  bool In(std::string_view v) const {
    return v.data() >= input.data() &&
           v.data() + v.size() <= input.data() + input.size();
  }
  bool OnString(const pomodoro::Place& p, std::string_view v) {
    (In(v) ? slices : copies)++;
    if (!p.in_array && In(p.key)) key_slices++;
    return true;
  }
};

static void TestZeroCopy() {
  const std::string input =
      "a = \"plain\"\nb = 'lit'\nc = \"\"\"\nmulti\nline\"\"\"\n"
      "d = '''multi\nliteral'''\n\"e\" = \"esc\\n\"\nf = \"\"\"a\r\nb\"\"\"\n";
  SliceChecker checker;
  checker.input = input;
  EXPECT(pomodoro::Parse(input, checker));
  EXPECT_EQ(checker.slices, 4);
  EXPECT_EQ(checker.copies, 2);
  EXPECT_EQ(checker.key_slices, 6);
}

struct Aborter : pomodoro::BaseHandler {
  int seen = 0;
  bool OnInteger(const pomodoro::Place&, int64_t v) {
    ++seen;
    return v != 3;
  }
};

static void TestAbort() {
  Aborter a;
  pomodoro::Result r = pomodoro::Parse("a = 1\nb = [2, 3, 4]\nc = 5", a);
  EXPECT_EQ(r.error, pomodoro::Error::kAborted);
  EXPECT_EQ(a.seen, 3);
  EXPECT_EQ(r.line, 2u);
}

static void TestNumbers() {
  EXPECT_EQ(Events("a = +99\nb = -17\nc = 1_000\nd = 0o755\ne = 0b1101\n"
                   "f = 0xDEAD_beef\ng = -0\nh = 9223372036854775807\n"
                   "i = -9223372036854775808\nj = 0x7FFFFFFFFFFFFFFF"),
            "#0.a 99\n#0.b -17\n#0.c 1000\n#0.d 493\n#0.e 13\n"
            "#0.f 3735928559\n#0.g 0\n#0.h 9223372036854775807\n"
            "#0.i -9223372036854775808\n#0.j 9223372036854775807\n");
  for (const char* bad :
       {"01", "1__0", "_1", "1_", "0x", "1.", ".1", "1e", "+0x1", "0X1F",
        "-0x1", "0x_1", "0b2", "0o8", "00", "-01", "1.e5", "1e_5", "1_e5",
        "1._5", "1.5_", "+", "-", "++1", "1-2", "0xG", "1.2.3", "infinity",
        "+nan1", "nan_", "Inf", "NaN", "1e+", "0b", "0o"}) {
    EXPECT_EQ(ErrorOf(std::string("a = ") + bad), pomodoro::Error::kSyntax);
  }
  EXPECT_EQ(ErrorOf("a = 0x8000000000000000"), pomodoro::Error::kInvalidValue);
  EXPECT_EQ(ErrorOf("a = 99999999999999999999999"),
            pomodoro::Error::kInvalidValue);
  EXPECT_EQ(Events("a = 6.626e-34\nb = 5e+22\nc = 1E6\nd = -2E-2\n"
                   "e = 224_617.445_991_228\nf = 1e06\ng = 123e-5"),
            "#0.a 6.6259999999999998e-34f\n#0.b 4.9999999999999996e+22f\n"
            "#0.c 1000000f\n#0.d -0.02f\n#0.e 224617.44599122801f\n"
            "#0.f 1000000f\n#0.g 0.00123f\n");
  struct Floats : pomodoro::BaseHandler {
    std::vector<double> v;
    bool OnFloat(const pomodoro::Place&, double d) {
      v.push_back(d);
      return true;
    }
  } floats;
  EXPECT(pomodoro::Parse("a = -0.0\nb = +0.0\nc = inf\nd = -inf\ne = nan\n"
                         "f = -nan\ng = 1e400\nh = -1e400\ni = 1e-400\n"
                         "j = +inf",
                         floats));
  EXPECT_EQ(floats.v.size(), 10u);
  if (floats.v.size() == 10) {
    EXPECT(floats.v[0] == 0 && std::signbit(floats.v[0]));
    EXPECT(floats.v[1] == 0 && !std::signbit(floats.v[1]));
    EXPECT(std::isinf(floats.v[2]) && floats.v[2] > 0);
    EXPECT(std::isinf(floats.v[3]) && floats.v[3] < 0);
    EXPECT(std::isnan(floats.v[4]) && std::isnan(floats.v[5]));
    EXPECT(std::isinf(floats.v[6]) && floats.v[6] > 0);
    EXPECT(std::isinf(floats.v[7]) && floats.v[7] < 0);
    EXPECT_EQ(floats.v[8], 0.0);
    EXPECT(std::isinf(floats.v[9]) && floats.v[9] > 0);
  }
  // A float longer than the stack buffer.
  const std::string digits(300, '1');
  EXPECT_EQ(Events("a = 0." + digits), "#0.a 0.1111111111111111f\n");
  EXPECT_EQ(Events("a = 1" + std::string(200, '0') + ".0"),
            "#0.a 9.9999999999999997e+199f\n");
}

static void TestDatetimes() {
  EXPECT_EQ(Events("odt = 1979-05-27T07:32:00Z\n"
                   "odt2 = 1979-05-27 00:32:00.999999-07:00\n"
                   "odt3 = 1979-05-27t07:32:00z\n"
                   "odt4 = 1979-05-27T07:32+05:30\n"
                   "ldt = 1979-05-27T07:32:00\n"
                   "ldt2 = 1979-05-27 07:32\n"
                   "ld = 1979-05-27\n"
                   "lt = 07:32:00.5\n"
                   "lt2 = 07:32\n"
                   "lt3 = 00:00:00.1234567891234\n"
                   "leap = 2000-02-29\n"
                   "sec60 = 23:59:60\n"),
            "#0.odt 1979-05-27T07:32:00Z\n"
            "#0.odt2 1979-05-27T00:32:00.999999-07:00\n"
            "#0.odt3 1979-05-27T07:32:00Z\n"
            "#0.odt4 1979-05-27T07:32:00+05:30\n"
            "#0.ldt 1979-05-27T07:32:00\n"
            "#0.ldt2 1979-05-27T07:32:00\n"
            "#0.ld 1979-05-27\n"
            "#0.lt 07:32:00.5\n"
            "#0.lt2 07:32:00\n"
            "#0.lt3 00:00:00.123456789\n"
            "#0.leap 2000-02-29\n"
            "#0.sec60 23:59:60\n");
  // A date followed by a comment, and a date in an array.
  EXPECT_EQ(Events("a = 1979-05-27 # x\nb = [1979-05-27]"),
            "#0.a 1979-05-27\n#0.b [#1]\n#1[0] 1979-05-27\n");
  for (const char* bad :
       {"1979-02-30", "1900-02-29", "1979-13-01", "1979-00-01", "1979-01-00",
        "1979-05-27T25:00:00", "1979-05-27T07:60:00", "1979-05-27T07:32:61",
        "1979-05-27T07:32:00+24:00",
        "1979-05-27T07:32:00+01:60"}) {
    EXPECT_EQ(ErrorOf(std::string("a = ") + bad), pomodoro::Error::kInvalidValue);
  }
  for (const char* bad :
       {"1979-05-27T", "1979-05-27T07", "1979-05-27T07:3", "1979-5-27",
        "79-05-27", "1979-05-27T07:32:00.", "1979-05-27T07:32:00+01",
        "1979-05-27T07:32:00+0100", "07:32:", "7:32:00", "07:32.5",
        "1979-05-27 07:32:00 Z", "1979-05-27T07:32:00Zx", "1979-05-27_07:32",
        "07:32:00+01:00", "07:32:00Z"}) {
    EXPECT_EQ(ErrorOf(std::string("a = ") + bad), pomodoro::Error::kSyntax);
  }
  char buf[pomodoro::kMaxDatetimeLength];
  pomodoro::Datetime dt;
  dt.kind = pomodoro::DatetimeKind::kOffsetDateTime;
  dt.year = 9999;
  dt.month = 12;
  dt.day = 31;
  dt.hour = 23;
  dt.minute = 59;
  dt.second = 60;
  dt.nanosecond = 999999999;
  dt.offset_minutes = -1439;
  const size_t n = pomodoro::FormatDatetime(dt, buf);
  EXPECT_EQ(n, pomodoro::kMaxDatetimeLength);
  EXPECT_EQ(std::string(buf, n), "9999-12-31T23:59:60.999999999-23:59");
  // Unvalidated fields, as a binding might pass them, stay in bounds: a
  // multiple of a second has no fraction.
  for (uint32_t ns : {1000000000u, 2000000000u, 4000000000u}) {
    dt.nanosecond = ns;
    const size_t m = pomodoro::FormatDatetime(dt, buf);
    EXPECT_EQ(std::string(buf, m), "9999-12-31T23:59:60-23:59");
  }
  dt.nanosecond = 1000000001;
  const size_t k = pomodoro::FormatDatetime(dt, buf);
  EXPECT_EQ(std::string(buf, k), "9999-12-31T23:59:60.000000001-23:59");
}

static void TestInput() {
  // A BOM is ignored; positions are relative to the text after it.
  EXPECT_EQ(Events("\xEF\xBB\xBF" "a = 1"), "#0.a 1\n");
  pomodoro::Result r = ParseResult("\xEF\xBB\xBF" "a = 1 x");
  EXPECT_EQ(r.column, 7u);
  // A BOM elsewhere is just a character (not allowed outside strings).
  EXPECT_EQ(ErrorOf("a = 1\n\xEF\xBB\xBF"), pomodoro::Error::kSyntax);
  EXPECT_EQ(Events("a = '\xEF\xBB\xBF'"), "#0.a \"\xEF\xBB\xBF\"\n");
  // CRLF everywhere.
  EXPECT_EQ(Events("a = 1\r\n[b]\r\nc = [\r\n1,\r\n] # x\r\n"),
            "#0.a 1\n#0.b {#1}\n#1.c [#2]\n#2[0] 1\n");
  // Comments: any character but controls.
  EXPECT(Valid("# \xE2\x82\xAC tab\t ok\na = 1 #\n#"));
  // Arrays and inline tables span lines, with comments.
  EXPECT(Valid("a = [\n  1, # one\n  2,\n]\nb = {\n  x = 1, # c\n  y = 2,\n}"));
  EXPECT(Valid("a = { }\nb = {\n}\nc = [ ]\nd = [\n]"));
  // Inputs of 4 GiB or more are rejected before they are read (the view
  // below is longer than its buffer, which is never read past its start).
  {
    const char small[8] = "a = 1\n";
    pomodoro::BaseHandler h;
    for (size_t size : {size_t{0xFFFFFFFF}, size_t{1} << 32, size_t{1} << 40}) {
      const pomodoro::Result too_large =
          pomodoro::Parse(std::string_view(small, size), h);
      EXPECT_EQ(too_large.error, pomodoro::Error::kInputTooLarge);
    }
  }
}

static void TestDepth() {
  std::string deep = "a = " + std::string(1000, '[') + std::string(1000, ']');
  EXPECT_EQ(ErrorOf(deep), pomodoro::Error::kDepthExceeded);
  deep = "a = " + std::string(256, '[') + std::string(256, ']');
  EXPECT(Valid(deep));
  deep = "a = " + std::string(257, '[') + std::string(257, ']');
  EXPECT_EQ(ErrorOf(deep), pomodoro::Error::kDepthExceeded);
  std::string tables = "a = ";
  for (int i = 0; i < 300; ++i) tables += "{b = ";
  tables += "1";
  for (int i = 0; i < 300; ++i) tables += "}";
  EXPECT_EQ(ErrorOf(tables), pomodoro::Error::kDepthExceeded);
  pomodoro::ParseOptions options;
  options.max_depth = 2;
  pomodoro::BaseHandler h;
  EXPECT(pomodoro::Parse("a = [[1]]", h, options));
  EXPECT_EQ(pomodoro::Parse("a = [[[1]]]", h, options).error,
            pomodoro::Error::kDepthExceeded);
  // In an inline table, the tables a dotted key creates count (the emitter
  // writes them as nested inline tables).
  std::string inner;
  for (int i = 0; i < 300; ++i) inner += "a.";
  EXPECT_EQ(ErrorOf("t = {" + inner + "b = 1}"),
            pomodoro::Error::kDepthExceeded);
  inner.clear();
  for (int i = 0; i < 254; ++i) inner += "a.";
  EXPECT(Valid("t = {" + inner + "b = 1}"));       // 255 levels
  EXPECT(Valid("t = {" + inner + "b = []}"));      // 256 levels
  EXPECT_EQ(ErrorOf("t = {" + inner + "b = [[]]}"),
            pomodoro::Error::kDepthExceeded);
  // Dotted keys and headers are not limited.
  std::string dotted = "a";
  for (int i = 0; i < 5000; ++i) dotted += ".a";
  EXPECT(Valid(dotted + ".x = 1\n[" + dotted + ".b]"));
}

static void TestLargeTables() {
  // Enough keys to grow the key index many times, in one table and spread
  // over many tables, with a duplicate at the end.
  std::string doc;
  for (int i = 0; i < 100000; ++i) {
    doc += "k" + std::to_string(i) + " = " + std::to_string(i) + "\n";
  }
  EXPECT(Valid(doc));
  EXPECT_EQ(ErrorOf(doc + "k77777 = 1\n"), pomodoro::Error::kDuplicateKey);
  doc.clear();
  for (int i = 0; i < 20000; ++i) {
    doc += "[t" + std::to_string(i) + "]\nx = 1\ny = 2\n";
  }
  EXPECT(Valid(doc));
  EXPECT_EQ(ErrorOf(doc + "[t123]\n"), pomodoro::Error::kDuplicateKey);
  doc.clear();
  for (int i = 0; i < 20000; ++i) doc += "[[a]]\nx = 1\n";
  EXPECT(Valid(doc));
}

// The key index keeps short lists of keys per table and moves a table's
// keys to a hash table once it has more than a few. Each case gives the
// same result with and without extra keys ("@" stands for them) that push
// the tables involved over that limit.
static void TestKeyLists() {
  static const char* const kCases[] = {
      "a = 1\n@a = 2",
      "@x = 1\n[x]",
      "[t]\n@k = 1\n[t.k]",
      "[t]\n@u.v = 1\n[t.u]",
      "[t]\n@u.v = 1\n[t.u.w]",
      "[t]\n@u.v = 1\nu.w = 2",
      "[t]\n@u.v = 1\nu.v = 2",
      "[t]\n@u = {v = 1}\n[t.u.w]",
      "[t]\n@u = {v = 1}\nu.w = 1",
      "[t]\n@[[t.a]]\n[t]",
      "[t]\n@[[t.a]]\nb = 1\n[[t.a]]\nb = 1",
      "[t]\n@[[t.a]]\n[t.a]",
      "x = {@a = 1, a = 2}",
      "x = {@a.b = 1, a.c = 2}",
      "x = {@a.b = 1, a = 2}",
      "x = [{@a = 1}, {@a = 1}]",
      "x = [{@a = 1, a = 2}]",
      "[a.b]\n@[a]\n@[a.b]",
      "[a.b]\n[a]\n@c = 1\n[a.b.c]",
      "[[e]]\n@x = 1\n[[e]]\n@x = 1\nx = 2",
      "[[e]]\n@x = 1\n[[e]]\n@y = 1\n[e.x]",
      "[[e]]\n@[e.s]\n@k = 1\n[[e]]\n[e.s]\nk = 1\n[e.s]",
  };
  for (const char* c : kCases) {
    std::string small, large;
    std::string pad;
    for (int i = 0; i < 20; ++i) pad += "pad" + std::to_string(i) + " = 0\n";
    std::string inline_pad;
    for (int i = 0; i < 20; ++i) inline_pad += "pad" + std::to_string(i) + " = 0, ";
    for (const char* p = c; *p; ++p) {
      if (*p != '@') {
        small += *p;
        large += *p;
        continue;
      }
      // Inside an inline table, pad with inline keys.
      int open = 0;
      for (const char* q = c; q < p; ++q) open += *q == '{' ? 1 : *q == '}' ? -1 : 0;
      large += open > 0 ? inline_pad : pad;
    }
    const std::string a = Json(small);
    const std::string b = Json(large);
    if ((a == "error") != (b == "error")) {
      fprintf(stderr, "key list case differs with padding:\n%s\n", c);
    }
    EXPECT((a == "error") == (b == "error"));
    EXPECT_EQ(ErrorOf(small), ErrorOf(large));
  }
}

// The nodes of an element of an array of tables are reused once the next
// element starts, when nothing else refers to them.
static void TestElementReuse() {
  EXPECT_EQ(Json("[[a]]\nx = 1\n[[a]]\nx = 2\n"),
            "{\"a\":[{\"x\":{\"type\":\"integer\",\"value\":\"1\"}},"
            "{\"x\":{\"type\":\"integer\",\"value\":\"2\"}}]}");
  EXPECT_EQ(ErrorOf("[[a]]\nx = 1\n[[a]]\nx = 2\nx = 3"),
            pomodoro::Error::kDuplicateKey);
  EXPECT(Valid("[[a]]\n[a.b]\n[[a]]\n[a.b]\n"));
  EXPECT_EQ(ErrorOf("[[a]]\n[a.b]\n[[a]]\n[a.b]\n[a.b]"),
            pomodoro::Error::kDuplicateKey);
  // Tables outside the element stay known.
  EXPECT_EQ(ErrorOf("[[a]]\n[b]\n[[a]]\n[b]"), pomodoro::Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("[[a]]\nx = 1\n[b]\ny = 1\n[[a]]\nx = 2\n[b]"),
            pomodoro::Error::kDuplicateKey);
  EXPECT_EQ(ErrorOf("[[a]]\n[b.c]\n[[a]]\n[b]\nc = 1"),
            pomodoro::Error::kDuplicateKey);
  EXPECT(Valid("[[a]]\nk = 1\n[[c]]\n[[a]]\nk = 2\n[[c]]\nk = 1"));
  EXPECT_EQ(ErrorOf("[[a]]\n[[c]]\nk = 1\n[[a]]\n[[c]]\nk = 1\nk = 2"),
            pomodoro::Error::kDuplicateKey);
  // Nested arrays of tables.
  EXPECT_EQ(Json("[[a]]\n[[a.b]]\nx = 1\n[[a.b]]\nx = 2\n[[a]]\n[[a.b]]\n"
                 "x = 3\n"),
            "{\"a\":[{\"b\":[{\"x\":{\"type\":\"integer\",\"value\":\"1\"}},"
            "{\"x\":{\"type\":\"integer\",\"value\":\"2\"}}]},"
            "{\"b\":[{\"x\":{\"type\":\"integer\",\"value\":\"3\"}}]}]}");
  EXPECT_EQ(ErrorOf("[[a]]\n[[a.b]]\n[[a]]\n[[a.b]]\nx = 1\nx = 2"),
            pomodoro::Error::kDuplicateKey);
  // Elements large enough to be hashed.
  std::string element = "[[a]]\n";
  for (int i = 0; i < 20; ++i) element += "k" + std::to_string(i) + " = 1\n";
  EXPECT(Valid(element + element + element));
  EXPECT_EQ(ErrorOf(element + element + "k7 = 2\n"),
            pomodoro::Error::kDuplicateKey);
  // Many elements, each with sub-tables.
  std::string doc;
  for (int i = 0; i < 5000; ++i) {
    doc += "[[p]]\nname = \"n\"\n[p.deps]\nx = 1\n[[p.f]]\ny = 1\n";
  }
  EXPECT(Valid(doc));
  EXPECT_EQ(ErrorOf(doc + "[p.deps]\n"), pomodoro::Error::kDuplicateKey);
}

// Every byte value at every position across the 16- and 8-byte blocks of
// the input check.
static void TestInputBlocks() {
  for (int pos = 0; pos < 48; ++pos) {
    for (int b = 0; b < 256; ++b) {
      if (b == '\n') continue;
      std::string doc = "#" + std::string(static_cast<size_t>(pos), 'x');
      doc += static_cast<char>(b);
      doc += std::string(20, 'x') + "\na = 1\n";
      const pomodoro::Result r = ParseResult(doc);
      pomodoro::Error want = pomodoro::Error::kNone;
      if (b >= 0x80) {
        want = pomodoro::Error::kInvalidEncoding;
      } else if ((b < 0x20 && b != '\t') || b == 0x7F) {
        want = pomodoro::Error::kInvalidCharacter;
      }
      EXPECT_EQ(r.error, want);
      if (want != pomodoro::Error::kNone) {
        EXPECT_EQ(r.line, 1u);
        EXPECT_EQ(r.column, static_cast<uint32_t>(pos + 2));
      }
    }
    // Multi-byte characters across block boundaries.
    for (const char* ch : {"\xC3\xA9", "\xE2\x82\xAC", "\xF0\x9F\x98\x80"}) {
      const std::string doc =
          "#" + std::string(static_cast<size_t>(pos), 'x') + ch + "x\na = 1";
      EXPECT(Valid(doc));
      // And in strings, which are scanned in blocks too.
      const std::string s = "a = \"" +
                            std::string(static_cast<size_t>(pos), 'x') + ch +
                            "\\\"\"\nb = '" +
                            std::string(static_cast<size_t>(pos), 'y') + "'";
      EXPECT(Valid(s));
    }
    // Strings ending at every position.
    const std::string body(static_cast<size_t>(pos), 'z');
    EXPECT_EQ(Events("a = \"" + body + "\""), "#0.a \"" + body + "\"\n");
    EXPECT_EQ(Events("a = '" + body + "'"), "#0.a \"" + body + "\"\n");
    EXPECT_EQ(Events("a = \"" + body + "\\n\""), "#0.a \"" + body + "\n\"\n");
    EXPECT_EQ(ErrorOf("a = \"" + body + "\n\""), pomodoro::Error::kSyntax);
  }
}

// OnStart() and OnArrayEnd().
static void TestStartAndEnd() {
  struct Recorder : pomodoro::BaseHandler {
    std::string out;
    bool OnStart(bool ascii) {
      out += ascii ? "start ascii\n" : "start utf8\n";
      return true;
    }
    bool OnArray(const pomodoro::Place&, pomodoro::Id id) {
      out += "array " + std::to_string(id) + "\n";
      return true;
    }
    bool OnArrayEnd(pomodoro::Id id) {
      out += "end " + std::to_string(id) + "\n";
      return true;
    }
    bool OnInteger(const pomodoro::Place& p, int64_t v) {
      out += std::to_string(p.parent) + ":" + std::to_string(v) + "\n";
      return true;
    }
  };
  Recorder r;
  EXPECT(pomodoro::Parse("a = [1, [2, []], {x = [3]}]\n[[t]]\nb = [4]\n"
                         "[[t]]\n",
                         r));
  EXPECT_EQ(r.out,
            "start ascii\narray 1\n1:1\narray 2\n2:2\narray 3\nend 3\nend 2\n"
            "array 5\n5:3\nend 5\nend 1\narray 6\narray 8\n8:4\nend 8\n");
  Recorder u;
  EXPECT(pomodoro::Parse("# caf\xC3\xA9\na = []", u));
  EXPECT_EQ(u.out, "start utf8\narray 1\nend 1\n");
  // A handler with OnArrayOfTables() gets arrays of tables there.
  struct Kinds : pomodoro::BaseHandler {
    std::string out;
    bool OnArray(const pomodoro::Place&, pomodoro::Id id) {
      out += "array " + std::to_string(id) + "\n";
      return true;
    }
    bool OnArrayOfTables(const pomodoro::Place&, pomodoro::Id id) {
      out += "tables " + std::to_string(id) + "\n";
      return true;
    }
  } kinds;
  EXPECT(pomodoro::Parse("a = [{}]\n[[t]]\n[[t]]\nb = []\n", kinds));
  EXPECT_EQ(kinds.out, "array 1\ntables 3\narray 6\n");
  // Returning false from either stops the parse.
  struct StopAtStart : pomodoro::BaseHandler {
    bool OnStart(bool) { return false; }
  } s;
  EXPECT_EQ(pomodoro::Parse("a = 1", s).error, pomodoro::Error::kAborted);
  struct StopAtEnd : pomodoro::BaseHandler {
    bool OnArrayEnd(pomodoro::Id) { return false; }
  } e;
  EXPECT_EQ(pomodoro::Parse("a = [1]\nb = 2", e).error,
            pomodoro::Error::kAborted);
  // ASCII input can still decode to non-ASCII strings, through escapes.
  struct Strings : pomodoro::BaseHandler {
    bool ascii = false;
    std::string value;
    bool OnStart(bool a) {
      ascii = a;
      return true;
    }
    bool OnString(const pomodoro::Place&, std::string_view v) {
      value.assign(v);
      return true;
    }
  } strings;
  EXPECT(pomodoro::Parse("a = \"\\u00E9\"", strings));
  EXPECT(strings.ascii);
  EXPECT_EQ(strings.value, "\xC3\xA9");
  // The tree builder checks that no element follows the end of its array.
  EXPECT(Json("a = [[1, 2], [3]]\nb = [{c = [4]}]\n[[d]]\n[[d]]\ne = []")
         != "error");
}

// The parsing cases of test/parallel/test-toml.js in nodejs/node#67874.
static void TestNodeCases() {
  EXPECT_EQ(Json("# comment\ntitle = \"TOML Example\" # trailing\n"
                 "\"quoted key\" = 'literal \\n'\na.b.c = 1\n\n[owner]\n"
                 "name = \"Tom\"\nenabled = true\nratio = 0.5\n\n"
                 "[[products]]\nname = \"Hammer\"\n\n[[products]]\n"
                 "name = \"Nail\"\nsku = 0x1F\n"),
            "{\"title\":{\"type\":\"string\",\"value\":\"TOML Example\"},"
            "\"quoted key\":{\"type\":\"string\",\"value\":\"literal \\\\n\"},"
            "\"a\":{\"b\":{\"c\":{\"type\":\"integer\",\"value\":\"1\"}}},"
            "\"owner\":{\"name\":{\"type\":\"string\",\"value\":\"Tom\"},"
            "\"enabled\":{\"type\":\"bool\",\"value\":\"true\"},"
            "\"ratio\":{\"type\":\"float\",\"value\":\"0.5\"}},"
            "\"products\":[{\"name\":{\"type\":\"string\",\"value\":\"Hammer\"}},"
            "{\"name\":{\"type\":\"string\",\"value\":\"Nail\"},"
            "\"sku\":{\"type\":\"integer\",\"value\":\"31\"}}]}");
  EXPECT_EQ(Events("b = 1\na = 2\n[d]\n[c]"),
            "#0.b 1\n#0.a 2\n#0.d {#1}\n#0.c {#2}\n");
  EXPECT_EQ(Events("a = [ 1, [2, \"x\"], { b = 3 }, ] # c"),
            "#0.a [#1]\n#1[0] 1\n#1[1] [#2]\n#2[0] 2\n#2[1] \"x\"\n"
            "#1[2] {#3}\n#3.b 3\n");
  EXPECT_EQ(Events("a = { b.c = 1, d = [] }"),
            "#0.a {#1}\n#1.b {#2}\n#2.c 1\n#1.d [#3]\n");
  EXPECT_EQ(Events("a = {\n  b = 1,\n}"), "#0.a {#1}\n#1.b 1\n");
  for (const char* bad :
       {"a = 1\na = 2", "[a]\n[a]", "a = 1\n[a]", "a = {}\n[a]",
        "a = {}\na.b = 1", "a = []\n[[a]]", "[a.b]\n[a]\nb = 1", "a = 1 b = 2",
        "a =", "= 1"}) {
    EXPECT(!Valid(bad));
  }
  EXPECT(Valid("[a.b]\nc = 1\n[a]\nd = 2"));
  EXPECT_EQ(Events("__proto__ = 1\nconstructor.x = 2"),
            "#0.__proto__ 1\n#0.constructor {#1}\n#1.x 2\n");
  EXPECT_EQ(Events("a = 07:32"), "#0.a 07:32:00\n");
}

int main() {
  TestEvents();
  TestEmptyAndQuotedKeys();
  TestTableRules();
  TestErrors();
  TestStrings();
  TestZeroCopy();
  TestAbort();
  TestNumbers();
  TestDatetimes();
  TestInput();
  TestDepth();
  TestLargeTables();
  TestKeyLists();
  TestElementReuse();
  TestInputBlocks();
  TestStartAndEnd();
  TestNodeCases();
  printf("%d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}
