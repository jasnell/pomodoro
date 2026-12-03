// pomodoro -- TOML emitter.
//
// SPDX-License-Identifier: MIT
//
// The emitter writes a TOML document from a sequence of calls. The document
// is the root table: it starts with its keys right away. No tree is built.
//
//   std::string out;
//   pomodoro::Emitter<> e(&out);  // or Emitter<MySink> e(MySink(...))
//   e.Key("title");  e.String("example");
//   e.Key("ports");  e.BeginArray(); e.Integer(80); e.EndArray();
//   e.Key("server"); e.BeginTable();
//   e.Key("host");   e.String("localhost");
//   e.EndTable();
//   if (!e.Finish()) { /* e.result().message */ }
//
// writes
//
//   title = "example"
//   ports = [80]
//
//   [server]
//   host = "localhost"
//
// Rules:
//  * In a table written with headers (the root, a [section], an element of
//    an [[array of tables]]), all plain key/value pairs must come before the
//    sub-tables and arrays of tables: TOML has no way to return to a table
//    after a sub-table. A value after a sub-table is an error.
//  * BeginTable() after a key in such a table starts a [section] (or, with
//    TableStyle::kInline, an inline table). Everywhere else (in arrays and
//    inline tables) tables are inline.
//  * BeginArrayOfTables() starts an [[array of tables]], whose elements must
//    be tables. In arrays and inline tables it is an inline array.
//  * A [section] that has only sub-tables gets no header of its own (it is
//    implied by theirs); an empty one is written as a header alone.
//  * No exceptions. Misuse (a value without a key, unbalanced End calls,
//    invalid UTF-8, ...) sets an error, after which every call returns false
//    and nothing more is written.
//
// The output is UTF-8 and valid TOML 1.0 (and so 1.1): keys are bare when
// possible, otherwise quoted; strings are basic strings with escapes, or
// literal strings when that avoids escaping backslashes or quotes; floats
// are written in the shortest form that reads back as the same value.

#ifndef POMODORO_EMITTER_HPP_
#define POMODORO_EMITTER_HPP_

#include "pomodoro.hpp"

#include <charconv>
#include <cstdio>
#include <cstring>
#include <type_traits>
#include <vector>

namespace pomodoro {

struct EmitOptions {
  // Write non-ASCII characters in strings and keys as escapes (\uXXXX,
  // \UXXXXXXXX), so that the output is pure ASCII.
  bool escape_non_ascii = false;
  // Maximum nesting depth of arrays and inline tables, as for the parser
  // (ParseOptions::max_depth). [Sections] are not limited.
  uint32_t max_depth = 256;
};

enum class EmitError : uint8_t {
  kNone = 0,
  kInvalidState,     // the call is not valid here (e.g. a value without a key)
  kInvalidUtf8,      // a string or key is not valid UTF-8
  kInvalidArgument,  // a datetime with fields out of range
  kDepthExceeded,    // nesting exceeded EmitOptions::max_depth
  kSinkFailed,       // the sink's Write() returned false
};

struct EmitResult {
  EmitError error = EmitError::kNone;
  const char* message = "";  // static string, never null
  explicit operator bool() const { return error == EmitError::kNone; }
};

enum class TableStyle : uint8_t {
  kSection,  // [header] where possible
  kInline,   // { key = value }
};

// Appends the output to a std::string.
class StringSink {
 public:
  explicit StringSink(std::string* out) : out_(out) {}
  bool Write(const char* data, size_t size) {
    out_->append(data, size);
    return true;
  }

 private:
  std::string* out_;
};

namespace detail {

// Bytes that a string cannot contain as is: controls, '"', '\\', DEL and
// non-ASCII (which is validated, and escaped when asked to).
inline uint64_t StringSpecialMask(uint64_t w) {
  const uint64_t control = ~(((w & ~kHighs) + kOnes * 0x60) | w) & kHighs;
  return control | ExactByte(w, '"') | ExactByte(w, '\\') |
         ExactByte(w, 0x7F) | (w & kHighs);
}

inline bool NeedsCheck(char c) {
  const auto u = static_cast<uint8_t>(c);
  return u < 0x20 || u >= 0x7F || c == '"' || c == '\\';
}

inline bool IsBareKey(std::string_view s) {
  if (s.empty()) return false;
  for (char c : s) {
    if (!Has(c, kBare)) return false;
  }
  return true;
}

// Writes a float so that it reads back as the same value, and as a float.
inline size_t FormatDouble(double v, char* buf) {
  if (std::isnan(v)) {
    memcpy(buf, "nan", 3);
    return 3;
  }
  if (std::isinf(v)) {
    if (v < 0) {
      memcpy(buf, "-inf", 4);
      return 4;
    }
    memcpy(buf, "inf", 3);
    return 3;
  }
  size_t n;
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L && \
    !defined(POMODORO_NO_FROM_CHARS)
  n = static_cast<size_t>(std::to_chars(buf, buf + 32, v).ptr - buf);
#else
  // The shortest of %.15g, %.16g and %.17g that reads back exactly.
  n = 0;
  for (int precision = 15; precision <= 17; ++precision) {
    n = static_cast<size_t>(snprintf(buf, 32, "%.*g", precision, v));
    double back;
    if (ParseDouble(std::string_view(buf, n), &back) && back == v) break;
  }
#endif
  bool is_float = false;
  for (size_t i = 0; i < n; ++i) {
    if (buf[i] == '.' || buf[i] == 'e' || buf[i] == 'E') is_float = true;
  }
  if (!is_float) {
    memcpy(buf + n, ".0", 2);
    n += 2;
  }
  return n;
}

inline bool ValidDatetime(const Datetime& dt) {
  const bool date = dt.kind != DatetimeKind::kLocalTime;
  const bool time = dt.kind != DatetimeKind::kLocalDate;
  if (static_cast<uint8_t>(dt.kind) > 3) return false;
  if (date && (dt.year > 9999 || dt.month < 1 || dt.month > 12 ||
               dt.day < 1 || dt.day > DaysInMonth(dt.year, dt.month))) {
    return false;
  }
  if (time && (dt.hour > 23 || dt.minute > 59 || dt.second > 60 ||
               dt.nanosecond > 999999999)) {
    return false;
  }
  if (dt.kind == DatetimeKind::kOffsetDateTime &&
      (dt.offset_minutes < -1439 || dt.offset_minutes > 1439)) {
    return false;
  }
  return true;
}

}  // namespace detail

template <typename Sink = StringSink>
class Emitter {
 public:
  template <typename S = Sink,
            typename = std::enable_if_t<std::is_same_v<S, StringSink>>>
  explicit Emitter(std::string* out, const EmitOptions& options = {})
      : sink_(out), options_(options) {
    Reset();
  }
  explicit Emitter(Sink sink, const EmitOptions& options = {})
      : sink_(std::move(sink)), options_(options) {
    Reset();
  }

  Emitter(const Emitter&) = delete;
  Emitter& operator=(const Emitter&) = delete;

  // Starts a new document with the same sink and options, keeping the
  // emitter's memory. Output not yet written to the sink is discarded.
  void Reset() {
    result_ = EmitResult();
    frames_.clear();
    frames_.push_back(Frame{kRootFrame});
    inline_depth_ = 0;
    path_.clear();
    key_.clear();
    has_key_ = false;
    buf_.clear();
    written_ = 0;
    ascii_ = true;
  }

  // A key in a table. The next call gives its value.
  bool Key(std::string_view key) {
    if (!ok()) return false;
    const uint8_t kind = frames_.back().kind;
    if (has_key_ || (kind != kRootFrame && kind != kSectionFrame &&
                     kind != kElementFrame && kind != kInlineTableFrame)) {
      return Fail(EmitError::kInvalidState, "a key is not expected here");
    }
    key_.clear();
    if (detail::IsBareKey(key)) {
      key_.append(key);
    } else if (!AppendBasic(&key_, key)) {
      return false;
    }
    has_key_ = true;
    return true;
  }

  bool String(std::string_view value) {
    if (!BeginValue()) return false;
    if (!AppendString(&buf_, value)) return false;
    return EndValue();
  }

  bool Integer(int64_t value) {
    if (!BeginValue()) return false;
    char buf[24];
    const auto r = std::to_chars(buf, buf + sizeof(buf), value);
    Append(buf, static_cast<size_t>(r.ptr - buf));
    return EndValue();
  }

  bool Float(double value) {
    if (!BeginValue()) return false;
    char buf[40];
    Append(buf, detail::FormatDouble(value, buf));
    return EndValue();
  }

  bool Bool(bool value) {
    if (!BeginValue()) return false;
    if (value) {
      Append("true", 4);
    } else {
      Append("false", 5);
    }
    return EndValue();
  }

  bool Datetime(const pomodoro::Datetime& value) {
    if (!ok()) return false;
    if (!detail::ValidDatetime(value)) {
      return Fail(EmitError::kInvalidArgument, "invalid datetime");
    }
    if (!BeginValue()) return false;
    char buf[kMaxDatetimeLength];
    Append(buf, FormatDatetime(value, buf));
    return EndValue();
  }

  // A table: a [section] after a key in a table written with headers
  // (unless `style` is kInline), an inline table anywhere else, or an
  // element of an array of tables.
  bool BeginTable(TableStyle style = TableStyle::kSection) {
    if (!ok()) return false;
    Frame& parent = frames_.back();
    if (parent.kind == kArrayOfTablesFrame) {
      if (!Push(kElementFrame)) return false;
      frames_[frames_.size() - 2].count++;
      Separate();
      Append("[[", 2);
      Append(path_.data(), path_.size());
      Append("]]\n", 3);
      frames_.back().header_written = true;
      return true;
    }
    if (IsBlock(parent.kind) && style == TableStyle::kSection) {
      if (!has_key_) {
        return Fail(EmitError::kInvalidState, "a table needs a key");
      }
      if (!StartSubsection()) return false;
      if (!Push(kSectionFrame)) return false;
      return true;
    }
    if (!BeginValue()) return false;
    if (!Push(kInlineTableFrame)) return false;
    Append("{", 1);
    return true;
  }

  bool EndTable() {
    if (!ok()) return false;
    Frame& f = frames_.back();
    if (has_key_) {
      return Fail(EmitError::kInvalidState, "a key without a value");
    }
    switch (f.kind) {
      case kSectionFrame:
        // An empty table needs its header; one with only sub-tables does
        // not.
        if (!f.header_written && !f.has_subsections) WriteHeader(f);
        path_.resize(f.path_size);
        frames_.pop_back();
        return true;
      case kElementFrame:
        frames_.pop_back();
        return true;
      case kInlineTableFrame:
        if (f.count) {
          Append(" }", 2);
        } else {
          Append("}", 1);
        }
        frames_.pop_back();
        --inline_depth_;
        return EndValue();
      default:
        return Fail(EmitError::kInvalidState, "EndTable() without a table");
    }
  }

  // An inline array.
  bool BeginArray() {
    if (!BeginValue()) return false;
    if (!Push(kArrayFrame)) return false;
    Append("[", 1);
    return true;
  }

  // An [[array of tables]] after a key in a table written with headers; its
  // elements must be tables. Anywhere else, an inline array.
  bool BeginArrayOfTables() {
    if (!ok()) return false;
    if (!IsBlock(frames_.back().kind)) return BeginArray();
    if (!has_key_) {
      return Fail(EmitError::kInvalidState, "an array of tables needs a key");
    }
    if (!StartSubsection()) return false;
    return Push(kArrayOfTablesFrame);
  }

  bool EndArray() {
    if (!ok()) return false;
    Frame& f = frames_.back();
    if (f.kind == kArrayOfTablesFrame) {
      if (f.count == 0) {
        return Fail(EmitError::kInvalidState,
                    "an array of tables needs at least one table");
      }
      path_.resize(f.path_size);
      frames_.pop_back();
      return true;
    }
    if (f.kind != kArrayFrame) {
      return Fail(EmitError::kInvalidState, "EndArray() without an array");
    }
    Append("]", 1);
    frames_.pop_back();
    --inline_depth_;
    return EndValue();
  }

  // Ends the document and writes the remaining output to the sink.
  bool Finish() {
    if (!ok()) return false;
    if (frames_.size() != 1 || has_key_) {
      return Fail(EmitError::kInvalidState, "the document is incomplete");
    }
    return Flush();
  }

  const EmitResult& result() const { return result_; }
  bool ok() const { return result_.error == EmitError::kNone; }
  // True if everything written so far is ASCII (lets a binding create a
  // one-byte string without scanning the output).
  bool ascii_only() const { return ascii_; }

 private:
  enum FrameKind : uint8_t {
    kRootFrame,
    kSectionFrame,        // [table]
    kElementFrame,        // a table in an [[array of tables]]
    kArrayOfTablesFrame,  // [[array of tables]]
    kArrayFrame,          // inline array
    kInlineTableFrame,    // inline table
  };

  struct Frame {
    uint8_t kind;
    bool header_written = false;
    bool has_subsections = false;  // a sub-table has started (block tables)
    uint32_t count = 0;            // entries or elements written
    size_t path_size = 0;          // path_ before this frame's key
  };

  static bool IsBlock(uint8_t kind) {
    return kind == kRootFrame || kind == kSectionFrame ||
           kind == kElementFrame;
  }

  static constexpr size_t kMaxBuffer = 65536;

  bool Fail(EmitError error, const char* message) {
    if (ok()) {
      result_.error = error;
      result_.message = message;
    }
    return false;
  }

  bool Push(uint8_t kind) {
    const bool inline_value = kind == kArrayFrame || kind == kInlineTableFrame;
    if (inline_value) {
      if (inline_depth_ >= options_.max_depth) {
        return Fail(EmitError::kDepthExceeded, "nesting too deep");
      }
      ++inline_depth_;
    }
    Frame f{kind};
    f.path_size = path_.size();
    if (kind == kSectionFrame || kind == kArrayOfTablesFrame) {
      if (!path_.empty()) path_.push_back('.');
      path_.append(key_);
      has_key_ = false;
    }
    frames_.push_back(f);
    return true;
  }

  // A sub-table (or array of tables) starts in the current block table.
  bool StartSubsection() {
    Frame& f = frames_.back();
    f.has_subsections = true;
    return true;
  }

  void Separate() {
    if (written_ + buf_.size() > 0) Append("\n", 1);
  }

  void WriteHeader(Frame& f) {
    Separate();
    Append("[", 1);
    Append(path_.data(), path_.size());
    Append("]\n", 2);
    f.header_written = true;
  }

  // Before a value: checks the context and writes the key or separator.
  bool BeginValue() {
    if (!ok()) return false;
    Frame& f = frames_.back();
    switch (f.kind) {
      case kRootFrame:
      case kSectionFrame:
      case kElementFrame:
        if (!has_key_) return Fail(EmitError::kInvalidState, "a value needs a key");
        if (f.has_subsections) {
          return Fail(EmitError::kInvalidState,
                      "a value after a sub-table in the same table");
        }
        if (f.kind == kSectionFrame && !f.header_written) WriteHeader(f);
        Append(key_.data(), key_.size());
        Append(" = ", 3);
        has_key_ = false;
        f.count++;
        return true;
      case kInlineTableFrame:
        if (!has_key_) return Fail(EmitError::kInvalidState, "a value needs a key");
        Append(f.count ? ", " : " ", f.count ? 2 : 1);
        Append(key_.data(), key_.size());
        Append(" = ", 3);
        has_key_ = false;
        f.count++;
        return true;
      case kArrayFrame:
        if (f.count) Append(", ", 2);
        f.count++;
        return true;
      default:
        return Fail(EmitError::kInvalidState,
                    "an array of tables can only contain tables");
    }
  }

  // After a value: ends the line in a block table.
  bool EndValue() {
    if (!ok()) return false;
    if (IsBlock(frames_.back().kind)) Append("\n", 1);
    if (buf_.size() >= kMaxBuffer) return Flush();
    return true;
  }

  void Append(const char* data, size_t size) { buf_.append(data, size); }

  bool Flush() {
    if (buf_.empty()) return true;
    if (!sink_.Write(buf_.data(), buf_.size())) {
      return Fail(EmitError::kSinkFailed, "the sink failed");
    }
    written_ += buf_.size();
    buf_.clear();
    return true;
  }

  // Writes a string value, as a literal string when that avoids escapes.
  bool AppendString(std::string* out, std::string_view s) {
    // Fast path: printable ASCII without quotes or backslashes.
    const char* p = s.data();
    const char* end = p + s.size();
    while (end - p >= 8) {
      if (detail::StringSpecialMask(detail::LoadWord(p))) break;
      p += 8;
    }
    while (p < end && !detail::NeedsCheck(*p)) ++p;
    if (p == end) {
      out->push_back('"');
      out->append(s);
      out->push_back('"');
      return true;
    }
    // Look at the rest: a literal string is possible when the only special
    // characters are quotes and backslashes (and tabs and, unless they must
    // be escaped, non-ASCII characters).
    // (The fast path skipped no apostrophes after p, but may have before.)
    bool literal = memchr(s.data(), '\'', static_cast<size_t>(p - s.data())) ==
                   nullptr;
    bool needs = false;  // quotes or backslashes, which a literal avoids
    for (const char* q = p; q < end;) {
      const auto u = static_cast<uint8_t>(*q);
      if (u >= 0x80) {
        const size_t n = detail::Utf8SequenceLength(
            reinterpret_cast<const uint8_t*>(q), static_cast<size_t>(end - q));
        if (n == 0) return Fail(EmitError::kInvalidUtf8, "invalid UTF-8");
        if (options_.escape_non_ascii) literal = false;
        q += n;
        continue;
      }
      if (*q == '"' || *q == '\\') {
        needs = true;
      } else if (*q == '\'' || (u < 0x20 && *q != '\t') || u == 0x7F) {
        literal = false;
      }
      ++q;
    }
    if (literal && needs) {
      out->push_back('\'');
      out->append(s);
      out->push_back('\'');
      if (ascii_) ascii_ = IsAscii(s);
      return true;
    }
    return AppendBasic(out, s);
  }

  static bool IsAscii(std::string_view s) {
    for (char c : s) {
      if (static_cast<uint8_t>(c) >= 0x80) return false;
    }
    return true;
  }

  // Writes a basic string ("..." with escapes).
  bool AppendBasic(std::string* out, std::string_view s) {
    out->push_back('"');
    const char* p = s.data();
    const char* end = p + s.size();
    const char* run = p;
    while (p < end) {
      if (end - p >= 8 && !detail::StringSpecialMask(detail::LoadWord(p))) {
        p += 8;
        continue;
      }
      const char c = *p;
      if (!detail::NeedsCheck(c)) {
        ++p;
        continue;
      }
      const auto u = static_cast<uint8_t>(c);
      if (u >= 0x80) {
        const size_t n = detail::Utf8SequenceLength(
            reinterpret_cast<const uint8_t*>(p), static_cast<size_t>(end - p));
        if (n == 0) return Fail(EmitError::kInvalidUtf8, "invalid UTF-8");
        if (!options_.escape_non_ascii) {
          ascii_ = false;
          p += n;
          continue;
        }
        out->append(run, static_cast<size_t>(p - run));
        uint32_t cp = static_cast<uint32_t>(u) & (n == 2 ? 0x1F : n == 3 ? 0x0F : 0x07);
        for (size_t k = 1; k < n; ++k) {
          cp = (cp << 6) | (static_cast<uint8_t>(p[k]) & 0x3F);
        }
        char buf[12];
        const int len = cp < 0x10000
                            ? snprintf(buf, sizeof(buf), "\\u%04X", cp)
                            : snprintf(buf, sizeof(buf), "\\U%08X", cp);
        out->append(buf, static_cast<size_t>(len));
        p += n;
        run = p;
        continue;
      }
      out->append(run, static_cast<size_t>(p - run));
      switch (c) {
        case '"': out->append("\\\"", 2); break;
        case '\\': out->append("\\\\", 2); break;
        case '\b': out->append("\\b", 2); break;
        case '\t': out->append("\\t", 2); break;
        case '\n': out->append("\\n", 2); break;
        case '\f': out->append("\\f", 2); break;
        case '\r': out->append("\\r", 2); break;
        default: {
          char buf[8];
          snprintf(buf, sizeof(buf), "\\u%04X", u);
          out->append(buf, 6);
        }
      }
      ++p;
      run = p;
    }
    out->append(run, static_cast<size_t>(p - run));
    out->push_back('"');
    return true;
  }

  Sink sink_;
  EmitOptions options_;
  EmitResult result_;
  std::vector<Frame> frames_;
  uint32_t inline_depth_ = 0;  // open arrays and inline tables
  std::string path_;  // the current header path, keys formatted
  std::string key_;   // the pending key, formatted
  bool has_key_ = false;
  std::string buf_;
  size_t written_ = 0;
  bool ascii_ = true;
};

}  // namespace pomodoro

#endif  // POMODORO_EMITTER_HPP_
