// Emits a tree::Document with pomodoro::Emitter, and compares documents.

#ifndef POMODORO_TEST_EMIT_TREE_H_
#define POMODORO_TEST_EMIT_TREE_H_

#include <pomodoro/emitter.hpp>

#include <algorithm>
#include <cmath>
#include <string>

#include "tree.h"

namespace tree {

// An array that is written as an [[array of tables]] in a block table.
inline bool IsArrayOfTables(const Document& doc, const Value& v) {
  if (v.kind != Kind::kArray || v.array.empty()) return false;
  for (size_t i : v.array) {
    if (doc.values[i].kind != Kind::kTable) return false;
  }
  return true;
}

// Whether a value in a block table is written after the plain values.
inline bool IsSubsection(const Document& doc, const Value& v) {
  return v.kind == Kind::kTable || IsArrayOfTables(doc, v);
}

template <typename E>
bool EmitValue(const Document& doc, size_t i, E* e);

template <typename E>
bool EmitEntries(const Document& doc, const Value& table, E* e) {
  // Plain values first, then sub-tables and arrays of tables.
  for (int pass = 0; pass < 2; ++pass) {
    for (const auto& [key, child] : table.table) {
      if (IsSubsection(doc, doc.values[child]) != (pass == 1)) continue;
      if (!e->Key(key) || !EmitValue(doc, child, e)) return false;
    }
  }
  return true;
}

template <typename E>
bool EmitValue(const Document& doc, size_t i, E* e) {
  const Value& v = doc.values[i];
  switch (v.kind) {
    case Kind::kTable:
      return e->BeginTable() && EmitEntries(doc, v, e) && e->EndTable();
    case Kind::kArray: {
      if (!(IsArrayOfTables(doc, v) ? e->BeginArrayOfTables()
                                    : e->BeginArray())) {
        return false;
      }
      for (size_t child : v.array) {
        if (!EmitValue(doc, child, e)) return false;
      }
      return e->EndArray();
    }
    case Kind::kString:
      return e->String(v.string);
    case Kind::kInteger:
      return e->Integer(v.integer);
    case Kind::kFloat:
      return e->Float(v.number);
    case Kind::kBool:
      return e->Bool(v.boolean);
    case Kind::kDatetime:
      return e->Datetime(v.datetime);
  }
  return false;
}

template <typename E>
bool EmitDocument(const Document& doc, E* e) {
  return EmitEntries(doc, doc.values[0], e) && e->Finish();
}

inline bool SameDatetime(const pomodoro::Datetime& a,
                         const pomodoro::Datetime& b) {
  return a.kind == b.kind && a.year == b.year && a.month == b.month &&
         a.day == b.day && a.hour == b.hour && a.minute == b.minute &&
         a.second == b.second && a.nanosecond == b.nanosecond &&
         a.offset_minutes == b.offset_minutes;
}

// Compares two values; tables are compared regardless of key order.
inline bool Same(const Document& a, size_t i, const Document& b, size_t j) {
  const Value& x = a.values[i];
  const Value& y = b.values[j];
  if (x.kind != y.kind) return false;
  switch (x.kind) {
    case Kind::kTable: {
      if (x.table.size() != y.table.size()) return false;
      for (const auto& [key, child] : x.table) {
        auto it = std::find_if(y.table.begin(), y.table.end(),
                               [&](const auto& e) { return e.first == key; });
        if (it == y.table.end() || !Same(a, child, b, it->second)) {
          return false;
        }
      }
      return true;
    }
    case Kind::kArray:
      if (x.array.size() != y.array.size()) return false;
      for (size_t k = 0; k < x.array.size(); ++k) {
        if (!Same(a, x.array[k], b, y.array[k])) return false;
      }
      return true;
    case Kind::kString:
      return x.string == y.string;
    case Kind::kInteger:
      return x.integer == y.integer;
    case Kind::kFloat:
      if (std::isnan(x.number)) return std::isnan(y.number);
      return x.number == y.number &&
             std::signbit(x.number) == std::signbit(y.number);
    case Kind::kBool:
      return x.boolean == y.boolean;
    case Kind::kDatetime:
      return SameDatetime(x.datetime, y.datetime);
  }
  return false;
}

inline bool Same(const Document& a, const Document& b) {
  return Same(a, 0, b, 0);
}

}  // namespace tree

#endif  // POMODORO_TEST_EMIT_TREE_H_
