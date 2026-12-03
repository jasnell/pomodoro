// A simple document tree built from parser events, for tests and tools.
// Values live in one vector and refer to each other by index.

#ifndef POMODORO_TEST_TREE_H_
#define POMODORO_TEST_TREE_H_

#include <pomodoro/pomodoro.hpp>

#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace tree {

enum class Kind { kTable, kArray, kString, kInteger, kFloat, kBool, kDatetime };

struct Value {
  Kind kind = Kind::kTable;
  std::string string;
  int64_t integer = 0;
  double number = 0;
  bool boolean = false;
  pomodoro::Datetime datetime;
  std::vector<std::pair<std::string, size_t>> table;  // key, value index
  std::vector<size_t> array;                          // value indices
};

struct Document {
  std::vector<Value> values;  // values[0] is the root table
};

// Builds a Document. Checks the handler contract as it goes: containers are
// reported before their contents, ids are consecutive, array indices are
// consecutive. A violation is reported through `contract_error`.
class Builder : public pomodoro::BaseHandler {
 public:
  // `check_keys` also checks that no key is reported twice in a table (a
  // linear search: quadratic for big tables, so the benchmark turns it off).
  explicit Builder(Document* doc, bool check_keys = true)
      : doc_(doc), check_keys_(check_keys) {
    doc_->values.clear();
    doc_->values.emplace_back();
    ids_.push_back(0);
    closed_.push_back(false);
  }

  bool OnTable(const pomodoro::Place& place, pomodoro::Id id) {
    return NewContainer(place, id, Kind::kTable);
  }
  bool OnArrayEnd(pomodoro::Id id) {
    if (id >= ids_.size() || doc_->values[ids_[id]].kind != Kind::kArray) {
      return Violation("end of an unknown array");
    }
    if (closed_[id]) return Violation("array ended twice");
    closed_[id] = true;
    return true;
  }
  bool OnArray(const pomodoro::Place& place, pomodoro::Id id) {
    return NewContainer(place, id, Kind::kArray);
  }
  bool OnString(const pomodoro::Place& place, std::string_view v) {
    Value value;
    value.kind = Kind::kString;
    value.string.assign(v);
    return Put(place, std::move(value));
  }
  bool OnInteger(const pomodoro::Place& place, int64_t v) {
    Value value;
    value.kind = Kind::kInteger;
    value.integer = v;
    return Put(place, std::move(value));
  }
  bool OnFloat(const pomodoro::Place& place, double v) {
    Value value;
    value.kind = Kind::kFloat;
    value.number = v;
    return Put(place, std::move(value));
  }
  bool OnBool(const pomodoro::Place& place, bool v) {
    Value value;
    value.kind = Kind::kBool;
    value.boolean = v;
    return Put(place, std::move(value));
  }
  bool OnDatetime(const pomodoro::Place& place, const pomodoro::Datetime& v) {
    Value value;
    value.kind = Kind::kDatetime;
    value.datetime = v;
    return Put(place, std::move(value));
  }

  const char* contract_error = nullptr;

 private:
  bool NewContainer(const pomodoro::Place& place, pomodoro::Id id, Kind kind) {
    if (id != ids_.size()) return Violation("container ids not consecutive");
    Value value;
    value.kind = kind;
    const size_t index = doc_->values.size();
    if (!Put(place, std::move(value))) return false;
    ids_.push_back(index);
    closed_.push_back(false);
    return true;
  }

  bool Put(const pomodoro::Place& place, Value value) {
    if (place.parent >= ids_.size()) return Violation("unknown parent id");
    const size_t parent = ids_[place.parent];
    if (closed_[place.parent]) return Violation("element after the end");
    const size_t index = doc_->values.size();
    doc_->values.push_back(std::move(value));
    Value& p = doc_->values[parent];
    if (place.in_array) {
      if (p.kind != Kind::kArray) return Violation("element of a non-array");
      if (place.index != p.array.size()) {
        return Violation("array indices not consecutive");
      }
      p.array.push_back(index);
    } else {
      if (p.kind != Kind::kTable) return Violation("key in a non-table");
      if (check_keys_) {
        for (const auto& entry : p.table) {
          if (entry.first == place.key) return Violation("duplicate key");
        }
      }
      p.table.emplace_back(std::string(place.key), index);
    }
    return true;
  }

  bool Violation(const char* what) {
    contract_error = what;
    return false;
  }

  Document* doc_;
  bool check_keys_;
  std::vector<size_t> ids_;  // container id -> value index
  std::vector<bool> closed_;  // container id -> an array that has ended
};

// --- Tagged JSON, as used by toml-test -------------------------------------

inline void AppendJsonString(std::string* out, std::string_view s) {
  out->push_back('"');
  for (char c : s) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (c == '"' || c == '\\') {
      out->push_back('\\');
      out->push_back(c);
    } else if (u < 0x20 || u == 0x7F) {
      char buf[8];
      snprintf(buf, sizeof(buf), "\\u%04x", u);
      out->append(buf);
    } else {
      out->push_back(c);
    }
  }
  out->push_back('"');
}

inline void AppendTagged(std::string* out, const char* type,
                         std::string_view value) {
  out->append("{\"type\":\"");
  out->append(type);
  out->append("\",\"value\":");
  AppendJsonString(out, value);
  out->push_back('}');
}

inline void AppendJson(std::string* out, const Document& doc, size_t i) {
  const Value& v = doc.values[i];
  switch (v.kind) {
    case Kind::kTable: {
      out->push_back('{');
      bool first = true;
      for (const auto& [key, child] : v.table) {
        if (!first) out->push_back(',');
        first = false;
        AppendJsonString(out, key);
        out->push_back(':');
        AppendJson(out, doc, child);
      }
      out->push_back('}');
      break;
    }
    case Kind::kArray: {
      out->push_back('[');
      for (size_t k = 0; k < v.array.size(); ++k) {
        if (k) out->push_back(',');
        AppendJson(out, doc, v.array[k]);
      }
      out->push_back(']');
      break;
    }
    case Kind::kString:
      AppendTagged(out, "string", v.string);
      break;
    case Kind::kInteger:
      AppendTagged(out, "integer", std::to_string(v.integer));
      break;
    case Kind::kFloat: {
      char buf[32];
      if (std::isnan(v.number)) {
        snprintf(buf, sizeof(buf), "nan");
      } else if (std::isinf(v.number)) {
        snprintf(buf, sizeof(buf), v.number < 0 ? "-inf" : "inf");
      } else {
        snprintf(buf, sizeof(buf), "%.17g", v.number);
      }
      AppendTagged(out, "float", buf);
      break;
    }
    case Kind::kBool:
      AppendTagged(out, "bool", v.boolean ? "true" : "false");
      break;
    case Kind::kDatetime: {
      char buf[pomodoro::kMaxDatetimeLength];
      const size_t n = pomodoro::FormatDatetime(v.datetime, buf);
      static const char* const kTypes[] = {"datetime", "datetime-local",
                                           "date-local", "time-local"};
      AppendTagged(out, kTypes[static_cast<int>(v.datetime.kind)],
                   std::string_view(buf, n));
      break;
    }
  }
}

}  // namespace tree

#endif  // POMODORO_TEST_TREE_H_
