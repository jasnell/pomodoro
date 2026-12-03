// libFuzzer harness for the emitter: the input is a sequence of emitter
// calls. A mirror tree follows the calls. Whenever the emitter accepts the
// whole sequence, its output must parse to exactly the mirrored data.
//
// The emitter does not check for duplicate keys (callers write each key of a
// table once), so sequences that repeat a key are skipped.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "emit_tree.h"

namespace {

const char* const kKeys[] = {"a", "b", "", "a b", "caf\xC3\xA9", "1",
                             "x.y", "q\"", "\xF0\x9F\x98\x80", "\xC3"};
const char* const kStrings[] = {
    "", "plain", "it's", "C:\\path", "say \"hi\"", "line\nbreak", "tab\t",
    "\x01\x7F", "caf\xC3\xA9", "\xF0\x9F\x98\x80", "'''", "\"\"\"", "\\",
    "\xFF", "a'b\"c\\d", "#not a comment"};

struct Reader {
  const uint8_t* p;
  const uint8_t* end;
  bool Done() const { return p >= end; }
  uint8_t Byte() { return p < end ? *p++ : 0; }
  uint64_t Word() {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v = (v << 8) | Byte();
    return v;
  }
};

struct Frame {
  size_t value;  // index in the mirror document
  bool array_of_tables;
};

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  Reader in{data, data + size};
  pomodoro::EmitOptions options;
  options.escape_non_ascii = in.Byte() & 1;
  options.max_depth = 32;
  std::string out;
  pomodoro::Emitter<> e(&out, options);
  tree::Document mirror;
  mirror.values.emplace_back();
  std::vector<Frame> frames{{0, false}};
  std::string key;
  bool has_key = false;

  // Adds a value to the mirror where the emitter puts it. Returns false for
  // a duplicate key.
  auto put = [&](tree::Value v) -> bool {
    tree::Value& parent = mirror.values[frames.back().value];
    const size_t index = mirror.values.size();
    if (parent.kind == tree::Kind::kTable) {
      for (const auto& entry : parent.table) {
        if (entry.first == key) return false;
      }
      parent.table.emplace_back(key, index);
      has_key = false;
    } else {
      parent.array.push_back(index);
    }
    mirror.values.push_back(std::move(v));
    return true;
  };
  auto container = [&](tree::Kind kind, bool aot) -> bool {
    tree::Value v;
    v.kind = kind;
    const size_t index = mirror.values.size();
    if (!put(std::move(v))) return false;
    frames.push_back({index, aot});
    return true;
  };

  while (!in.Done()) {
    const uint8_t op = in.Byte() % 12;
    // Mirror the call only if the emitter accepts it: an emitter error ends
    // the sequence (and is fine).
    switch (op) {
      case 0: {
        const char* k = kKeys[in.Byte() % (sizeof(kKeys) / sizeof(*kKeys))];
        if (!e.Key(k)) return 0;
        key = k;
        has_key = true;
        break;
      }
      case 1: {
        const char* s =
            kStrings[in.Byte() % (sizeof(kStrings) / sizeof(*kStrings))];
        tree::Value v;
        v.kind = tree::Kind::kString;
        v.string = s;
        const std::string saved = key;
        const bool keyed = has_key;
        if (!e.String(s)) return 0;
        key = saved;
        has_key = keyed;
        if (!put(std::move(v))) return 0;
        break;
      }
      case 2: case 3: case 4: case 5: {
        tree::Value v;
        bool ok;
        if (op == 2) {
          v.kind = tree::Kind::kInteger;
          v.integer = static_cast<int64_t>(in.Word());
          ok = e.Integer(v.integer);
        } else if (op == 3) {
          v.kind = tree::Kind::kFloat;
          const uint64_t bits = in.Word();
          memcpy(&v.number, &bits, 8);
          ok = e.Float(v.number);
        } else if (op == 4) {
          v.kind = tree::Kind::kBool;
          v.boolean = in.Byte() & 1;
          ok = e.Bool(v.boolean);
        } else {
          v.kind = tree::Kind::kDatetime;
          pomodoro::Datetime& dt = v.datetime;
          dt.kind = static_cast<pomodoro::DatetimeKind>(in.Byte() % 4);
          dt.year = static_cast<uint16_t>(in.Byte() * 40);
          dt.month = in.Byte() % 13;
          dt.day = in.Byte() % 32;
          dt.hour = in.Byte() % 25;
          dt.minute = in.Byte() % 61;
          dt.second = in.Byte() % 62;
          dt.nanosecond = static_cast<uint32_t>(in.Word() % 1100000000u);
          dt.offset_minutes = static_cast<int16_t>(
              static_cast<int>(in.Word() % 2881) - 1440);
          ok = e.Datetime(dt);
          // The parser reports only the fields the kind has.
          if (dt.kind == pomodoro::DatetimeKind::kLocalTime) {
            dt.year = dt.month = dt.day = 0;
          }
          if (dt.kind == pomodoro::DatetimeKind::kLocalDate) {
            dt.hour = dt.minute = dt.second = 0;
            dt.nanosecond = 0;
          }
          if (dt.kind != pomodoro::DatetimeKind::kOffsetDateTime) {
            dt.offset_minutes = 0;
          }
        }
        if (!ok) return 0;
        if (!put(std::move(v))) return 0;
        break;
      }
      case 6:
      case 7: {
        const bool inline_table = op == 7;
        if (!e.BeginTable(inline_table ? pomodoro::TableStyle::kInline
                                       : pomodoro::TableStyle::kSection)) {
          return 0;
        }
        if (!container(tree::Kind::kTable, false)) return 0;
        break;
      }
      case 8:
        if (!e.EndTable()) return 0;
        frames.pop_back();
        break;
      case 9:
      case 10:
        if (!(op == 9 ? e.BeginArray() : e.BeginArrayOfTables())) return 0;
        if (!container(tree::Kind::kArray, op == 10)) return 0;
        break;
      case 11:
        if (!e.EndArray()) return 0;
        frames.pop_back();
        break;
    }
  }
  if (!e.Finish()) return 0;

  tree::Document parsed;
  tree::Builder builder(&parsed);
  const pomodoro::Result r = pomodoro::Parse(out, builder);
  if (!r) {
    fprintf(stderr, "emitted invalid TOML (%u:%u %s):\n%s\n", r.line,
            r.column, r.message, out.c_str());
    abort();
  }
  if (!tree::Same(mirror, parsed)) {
    fprintf(stderr, "emitted different data:\n%s\n", out.c_str());
    abort();
  }
  if (options.escape_non_ascii) {
    for (char c : out) {
      if (static_cast<uint8_t>(c) >= 0x80) {
        fprintf(stderr, "non-ASCII output:\n%s\n", out.c_str());
        abort();
      }
    }
  }
  return 0;
}
