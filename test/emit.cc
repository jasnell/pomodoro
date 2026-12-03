// Emitter tests: formatting, misuse, and round trips. Every valid case of
// toml-test (given as the argument) must survive parse -> emit -> parse with
// the same data, and re-emitting must reproduce the output exactly.

#include <pomodoro/emitter.hpp>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <random>
#include <string>
#include <vector>

#include "emit_tree.h"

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

#define EXPECT_EQ(a, b)                                                    \
  do {                                                                     \
    ++checks;                                                              \
    const std::string a_ = (a);                                            \
    const std::string b_ = (b);                                            \
    if (a_ != b_) {                                                        \
      ++failures;                                                          \
      fprintf(stderr, "%s:%d: EXPECT_EQ(%s, %s) failed\n  actual:\n%s\n"   \
                      "  expected:\n%s\n", __FILE__, __LINE__, #a, #b,     \
              a_.c_str(), b_.c_str());                                     \
    }                                                                      \
  } while (0)

using pomodoro::EmitError;
using pomodoro::Emitter;
using pomodoro::TableStyle;

static bool ParseDoc(std::string_view text, tree::Document* doc) {
  tree::Builder builder(doc);
  return bool(pomodoro::Parse(text, builder));
}

// Reformats `text`, or returns "error: ...".
static std::string Format(std::string_view text,
                          const pomodoro::EmitOptions& options = {}) {
  tree::Document doc;
  if (!ParseDoc(text, &doc)) return "error: parse";
  std::string out;
  Emitter<> e(&out, options);
  if (!tree::EmitDocument(doc, &e)) {
    return std::string("error: ") + e.result().message;
  }
  return out;
}

static void TestValues() {
  std::string out;
  Emitter<> e(&out);
  e.Key("s");
  e.String("hello");
  e.Key("i");
  e.Integer(-9223372036854775807 - 1);
  e.Key("f");
  e.Float(0.1);
  e.Key("g");
  e.Float(-0.0);
  e.Key("h");
  e.Float(1e300);
  e.Key("j");
  e.Float(3);
  e.Key("k");
  e.Float(INFINITY);
  e.Key("l");
  e.Float(-INFINITY);
  e.Key("m");
  e.Float(NAN);
  e.Key("b");
  e.Bool(true);
  e.Key("c");
  e.Bool(false);
  pomodoro::Datetime dt;
  dt.kind = pomodoro::DatetimeKind::kOffsetDateTime;
  dt.year = 1979;
  dt.month = 5;
  dt.day = 27;
  dt.hour = 7;
  dt.minute = 32;
  dt.nanosecond = 500000000;
  dt.offset_minutes = -420;
  e.Key("d");
  e.Datetime(dt);
  EXPECT(e.Finish());
  EXPECT(e.ascii_only());
  EXPECT_EQ(out,
            "s = \"hello\"\ni = -9223372036854775808\nf = 0.1\ng = -0.0\n"
            "h = 1e+300\nj = 3.0\nk = inf\nl = -inf\nm = nan\nb = true\n"
            "c = false\nd = 1979-05-27T07:32:00.5-07:00\n");
}

static void TestStrings() {
  auto one = [](std::string_view s, const pomodoro::EmitOptions& o = {}) {
    std::string out;
    Emitter<> e(&out, o);
    e.Key("a");
    e.String(s);
    if (!e.Finish()) return std::string("error: ") + e.result().message;
    return out;
  };
  EXPECT_EQ(one(""), "a = \"\"\n");
  EXPECT_EQ(one("a \"b\"\n\x01"), "a = \"a \\\"b\\\"\\n\\u0001\"\n");
  EXPECT_EQ(one("C:\\Users\\x"), "a = 'C:\\Users\\x'\n");
  EXPECT_EQ(one("say \"hi\""), "a = 'say \"hi\"'\n");
  EXPECT_EQ(one("it's \"x\""), "a = \"it's \\\"x\\\"\"\n");
  EXPECT_EQ(one("tab\there"), "a = \"tab\\there\"\n");
  EXPECT_EQ(one("tab\t\\"), "a = 'tab\t\\'\n");
  EXPECT_EQ(one("\b\f\r\x1B\x7F"), "a = \"\\b\\f\\r\\u001B\\u007F\"\n");
  EXPECT_EQ(one("caf\xC3\xA9 \xF0\x9F\x98\x80"),
            "a = \"caf\xC3\xA9 \xF0\x9F\x98\x80\"\n");
  pomodoro::EmitOptions ascii;
  ascii.escape_non_ascii = true;
  EXPECT_EQ(one("caf\xC3\xA9 \xF0\x9F\x98\x80", ascii),
            "a = \"caf\\u00E9 \\U0001F600\"\n");
  EXPECT_EQ(one("\\\xC3\xA9", ascii), "a = \"\\\\\\u00E9\"\n");
  EXPECT_EQ(one("\xFF"), "error: invalid UTF-8");
  EXPECT_EQ(one("\\\xED\xA0\x80"), "error: invalid UTF-8");
  // Long strings, at every alignment of the 8-byte scan.
  for (size_t i = 0; i < 20; ++i) {
    const std::string pad(i, 'x');
    EXPECT_EQ(one(pad), "a = \"" + pad + "\"\n");
    EXPECT_EQ(one(pad + "\""), "a = '" + pad + "\"'\n");
    EXPECT_EQ(one(pad + "\n"), "a = \"" + pad + "\\n\"\n");
  }
}

static void TestKeys() {
  std::string out;
  Emitter<> e(&out);
  for (const char* k : {"bare-key_1", "needs quote", "", "a.b", "caf\xC3\xA9",
                        "q\"", "1234"}) {
    e.Key(k);
    e.Integer(1);
  }
  EXPECT(e.Finish());
  EXPECT(!e.ascii_only());
  EXPECT_EQ(out,
            "bare-key_1 = 1\n\"needs quote\" = 1\n\"\" = 1\n\"a.b\" = 1\n"
            "\"caf\xC3\xA9\" = 1\n\"q\\\"\" = 1\n1234 = 1\n");
  out.clear();
  e.Reset();
  e.Key("a b");
  e.BeginTable();
  e.Key("c.d");
  e.BeginTable();
  e.Key("x");
  e.Integer(1);
  e.EndTable();
  e.EndTable();
  EXPECT(e.Finish());
  EXPECT_EQ(out, "[\"a b\".\"c.d\"]\nx = 1\n");
}

static void TestTables() {
  std::string out;
  Emitter<> e(&out);
  // A table with only sub-tables gets no header; an empty one does.
  e.Key("top");
  e.Integer(1);
  e.Key("a");
  e.BeginTable();
  e.Key("b");
  e.BeginTable();
  e.Key("c");
  e.Integer(2);
  e.EndTable();
  e.Key("empty");
  e.BeginTable();
  e.EndTable();
  e.EndTable();
  // Arrays of tables, with sub-tables and nested arrays of tables.
  e.Key("p");
  e.BeginArrayOfTables();
  e.BeginTable();
  e.Key("n");
  e.Integer(1);
  e.Key("sub");
  e.BeginTable();
  e.Key("x");
  e.Integer(2);
  e.EndTable();
  e.Key("v");
  e.BeginArrayOfTables();
  e.BeginTable();
  e.EndTable();
  e.EndArray();
  e.EndTable();
  e.BeginTable();
  e.EndTable();
  e.EndArray();
  // Inline tables: requested, or in arrays.
  e.Key("i");
  e.BeginTable();
  e.Key("t");
  e.BeginTable(TableStyle::kInline);
  e.Key("x");
  e.Integer(1);
  e.Key("y");
  e.BeginTable();
  e.EndTable();
  e.EndTable();
  e.Key("arr");
  e.BeginArray();
  e.BeginTable();
  e.Key("z");
  e.BeginArrayOfTables();  // inline here
  e.BeginTable();
  e.EndTable();
  e.EndArray();
  e.EndTable();
  e.BeginArray();
  e.EndArray();
  e.EndArray();
  e.EndTable();
  EXPECT(e.Finish());
  EXPECT_EQ(out,
            "top = 1\n"
            "\n[a.b]\nc = 2\n"
            "\n[a.empty]\n"
            "\n[[p]]\nn = 1\n"
            "\n[p.sub]\nx = 2\n"
            "\n[[p.v]]\n"
            "\n[[p]]\n"
            "\n[i]\nt = { x = 1, y = {} }\narr = [{ z = [{}] }, []]\n");
  tree::Document doc;
  EXPECT(ParseDoc(out, &doc));
}

static void TestMisuse() {
  auto check = [](auto&& calls, EmitError error, const char* message) {
    std::string out;
    Emitter<> e(&out);
    calls(e);
    EXPECT(!e.Finish());
    EXPECT(e.result().error == error);
    if (strcmp(e.result().message, message) != 0) {
      ++failures;
      fprintf(stderr, "unexpected message: %s (expected %s)\n",
              e.result().message, message);
    }
    // Nothing more is written after an error.
    const std::string before = out;
    EXPECT(!e.Key("x"));
    EXPECT(!e.Integer(1));
    EXPECT_EQ(out, before);
  };
  using E = Emitter<>;
  check([](E& e) { e.Integer(1); }, EmitError::kInvalidState,
        "a value needs a key");
  check([](E& e) { e.Key("a"); e.Key("b"); }, EmitError::kInvalidState,
        "a key is not expected here");
  check([](E& e) { e.Key("a"); }, EmitError::kInvalidState,
        "the document is incomplete");
  check([](E& e) { e.BeginTable(); }, EmitError::kInvalidState,
        "a table needs a key");
  check([](E& e) { e.EndTable(); }, EmitError::kInvalidState,
        "EndTable() without a table");
  check([](E& e) { e.EndArray(); }, EmitError::kInvalidState,
        "EndArray() without an array");
  check([](E& e) { e.Key("a"); e.BeginArray(); e.EndTable(); },
        EmitError::kInvalidState, "EndTable() without a table");
  check([](E& e) { e.Key("a"); e.BeginArray(); e.Key("b"); },
        EmitError::kInvalidState, "a key is not expected here");
  check([](E& e) { e.Key("a"); e.BeginTable(); e.Key("b"); e.EndTable(); },
        EmitError::kInvalidState, "a key without a value");
  check([](E& e) { e.Key("a"); e.BeginArrayOfTables(); e.Integer(1); },
        EmitError::kInvalidState, "an array of tables can only contain tables");
  check([](E& e) { e.Key("a"); e.BeginArrayOfTables(); e.EndArray(); },
        EmitError::kInvalidState, "an array of tables needs at least one table");
  check([](E& e) {
          e.Key("t");
          e.BeginTable();
          e.EndTable();
          e.Key("late");
          e.Integer(1);
        },
        EmitError::kInvalidState, "a value after a sub-table in the same table");
  check([](E& e) {
          e.Key("t");
          e.BeginTable();
          e.Key("u");
          e.BeginTable();
          e.EndTable();
          e.Key("late");
          e.BeginTable(TableStyle::kInline);
        },
        EmitError::kInvalidState, "a value after a sub-table in the same table");
  check([](E& e) { e.Key("\xC3"); }, EmitError::kInvalidUtf8, "invalid UTF-8");
  check([](E& e) {
          pomodoro::Datetime dt;
          dt.month = 2;
          dt.day = 30;
          dt.year = 2001;
          e.Key("d");
          e.Datetime(dt);
        },
        EmitError::kInvalidArgument, "invalid datetime");
  check([](E& e) {
          e.Key("a");
          for (int i = 0; i < 300; ++i) e.BeginArray();
        },
        EmitError::kDepthExceeded, "nesting too deep");
  // Sections are not limited: 1000 nested tables are fine.
  std::string out;
  Emitter<> e(&out);
  for (int i = 0; i < 1000; ++i) {
    e.Key("t");
    e.BeginTable();
  }
  e.Key("x");
  e.Integer(1);
  for (int i = 0; i < 1000; ++i) e.EndTable();
  EXPECT(e.Finish());
  tree::Document doc;
  EXPECT(ParseDoc(out, &doc));
}

struct ChunkSink {
  std::vector<std::string>* chunks;
  bool fail = false;
  bool Write(const char* data, size_t size) {
    chunks->emplace_back(data, size);
    return !fail;
  }
};

static void TestSinksAndReset() {
  std::vector<std::string> chunks;
  Emitter<ChunkSink> e(ChunkSink{&chunks});
  const std::string value(1000, 'v');
  for (int i = 0; i < 200; ++i) {
    e.Key("k" + std::to_string(i));
    e.String(value);
  }
  EXPECT(e.Finish());
  EXPECT(chunks.size() >= 3);
  std::string all;
  for (const auto& c : chunks) all += c;
  tree::Document doc;
  EXPECT(ParseDoc(all, &doc));
  EXPECT(doc.values[0].table.size() == 200);

  Emitter<ChunkSink> failing(ChunkSink{&chunks, true});
  failing.Key("a");
  failing.Integer(1);
  EXPECT(!failing.Finish());
  EXPECT(failing.result().error == EmitError::kSinkFailed);

  // Reset() starts over, also after an error.
  std::string out;
  Emitter<> r(&out);
  r.Integer(1);
  EXPECT(!r.ok());
  r.Reset();
  r.Key("a");
  r.Integer(1);
  EXPECT(r.Finish());
  out.clear();
  r.Reset();
  r.Key("b");
  r.Bool(true);
  EXPECT(r.Finish());
  EXPECT_EQ(out, "b = true\n");

  // A value may point into the output string, which writing the key moves.
  // Each document holds all the output so far, so the string outgrows its
  // capacity several times.
  std::string grown(100, 'p');
  std::string expected = grown;
  for (int i = 0; i < 14; ++i) {
    const std::string copy = expected;
    Emitter<> a(&expected);
    EXPECT(a.Key("k") && a.String(copy) && a.Finish());
    Emitter<> b(&grown);
    EXPECT(b.Key("k") && b.String(grown) && b.Finish());
  }
  EXPECT(grown.size() > (1u << 20));
  EXPECT(grown == expected);
}

static void TestFloats() {
  // Random bit patterns read back exactly (NaN aside).
  std::mt19937_64 rng(12345);
  int bad = 0;
  for (int i = 0; i < 200000; ++i) {
    const uint64_t bits = rng();
    double v;
    memcpy(&v, &bits, sizeof(v));
    std::string out;
    Emitter<> e(&out);
    e.Key("f");
    e.Float(v);
    e.Finish();
    struct F : pomodoro::BaseHandler {
      double v = 0;
      bool is_float = false;
      bool OnFloat(const pomodoro::Place&, double d) {
        v = d;
        is_float = true;
        return true;
      }
    } f;
    if (!pomodoro::Parse(out, f) || !f.is_float) {
      ++bad;
      continue;
    }
    if (std::isnan(v) ? !std::isnan(f.v) : memcmp(&v, &f.v, 8) != 0) ++bad;
  }
  EXPECT(bad == 0);
}

// The fixed-notation fast path writes exactly what std::to_chars writes,
// wherever it applies.
static void TestFastFloats() {
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L
  std::mt19937_64 rng(777);
  size_t used = 0, differ = 0;
  auto check = [&](double v) {
    char fast[64];
    const size_t n = pomodoro::detail::FormatFixedFast(v, fast);
    if (n == 0) return;
    ++used;
    char ref[64];
    const size_t m =
        static_cast<size_t>(std::to_chars(ref, ref + sizeof(ref), v).ptr - ref);
    if (n != m || memcmp(fast, ref, n) != 0) {
      if (differ++ < 5) {
        fprintf(stderr, "fast %.*s, to_chars %.*s\n", static_cast<int>(n),
                fast, static_cast<int>(m), ref);
      }
    }
  };
  static const double kPow10[] = {1e0, 1e1, 1e2,  1e3,  1e4,  1e5,  1e6,  1e7,
                                  1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15,
                                  1e16, 1e17};
  for (int i = 0; i < 3000000; ++i) {
    // Short decimals of every magnitude the fast path covers, and their
    // neighbors (which mostly need 17 digits).
    const uint64_t digits = rng() % 1000000000000000000ULL >> (rng() % 60);
    const double v = static_cast<double>(digits) / kPow10[rng() % 18] *
                     (rng() & 1 ? 1 : -1);
    check(v);
    check(std::nextafter(v, 1e300));
    check(std::nextafter(v, -1e300));
    uint64_t bits = rng();
    double r;
    memcpy(&r, &bits, sizeof(r));
    check(r);
  }
  for (double v : {0.001, 0.0011, 0.1, 0.2, 0.3, 0.1 + 0.2, 1.5, 999999.5,
                   1e6 + 0.5, 123456789.125, 1e13 + 0.5, 99999999999999.9,
                   0.30000000000000004, 1.0000000000000002, 2.5e-3}) {
    check(v);
    check(-v);
  }
  printf("fast float path: %zu values, %zu differ from to_chars\n", used,
         differ);
  EXPECT(used > 1000000);
  EXPECT(differ == 0);
#endif
}

// Round trip of every valid toml-test case.
static void TestSuite(const std::string& root) {
  const std::string list = root + "/tests/files-toml-1.1.0";
  FILE* f = fopen(list.c_str(), "rb");
  if (!f) {
    fprintf(stderr, "cannot open %s (run test/fetch-suite.sh)\n", list.c_str());
    ++failures;
    return;
  }
  char line[1024];
  int cases = 0;
  while (fgets(line, sizeof(line), f)) {
    std::string name(line);
    while (!name.empty() && (name.back() == '\n' || name.back() == '\r')) {
      name.pop_back();
    }
    if (name.rfind("valid/", 0) != 0 || name.size() < 5 ||
        name.substr(name.size() - 5) != ".toml") {
      continue;
    }
    FILE* in = fopen((root + "/tests/" + name).c_str(), "rb");
    if (!in) continue;
    std::string text;
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) text.append(buf, n);
    fclose(in);
    ++cases;
    for (bool ascii : {false, true}) {
      pomodoro::EmitOptions options;
      options.escape_non_ascii = ascii;
      tree::Document original, again;
      if (!ParseDoc(text, &original)) {
        fprintf(stderr, "%s: does not parse\n", name.c_str());
        ++failures;
        break;
      }
      std::string out;
      Emitter<> e(&out, options);
      const bool emitted = tree::EmitDocument(original, &e);
      ++checks;
      if (!emitted || !ParseDoc(out, &again) || !tree::Same(original, again)) {
        ++failures;
        fprintf(stderr, "%s (ascii %d): round trip failed (%s):\n%s\n",
                name.c_str(), ascii, e.result().message, out.c_str());
        continue;
      }
      EXPECT_EQ(Format(out, options), out);
      if (ascii) {
        bool pure = true;
        for (char c : out) pure = pure && static_cast<uint8_t>(c) < 0x80;
        EXPECT(pure);
        EXPECT(e.ascii_only());
      }
    }
  }
  fclose(f);
  printf("round-tripped %d toml-test cases\n", cases);
  EXPECT(cases > 200);
}

int main(int argc, char** argv) {
  TestValues();
  TestStrings();
  TestKeys();
  TestTables();
  TestMisuse();
  TestSinksAndReset();
  TestFloats();
  TestFastFloats();
  if (argc > 1) TestSuite(argv[1]);
  printf("%d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}
