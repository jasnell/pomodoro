// libFuzzer harness for the parser. For every input:
//  * parsing must not crash, and the events must follow the handler contract
//    (checked by tree::Builder);
//  * a valid document must survive parse -> emit -> parse with the same
//    data, and re-emitting must reproduce the output;
//  * aborting from a handler at any event must stop with kAborted.

#include <cstdio>
#include <cstdlib>
#include <string>

#include "emit_tree.h"

namespace {

struct AbortAt : pomodoro::BaseHandler {
  size_t left;
  bool Tick() { return left-- > 0; }
  bool OnTable(const pomodoro::Place&, pomodoro::Id) { return Tick(); }
  bool OnArray(const pomodoro::Place&, pomodoro::Id) { return Tick(); }
  bool OnString(const pomodoro::Place&, std::string_view) { return Tick(); }
  bool OnInteger(const pomodoro::Place&, int64_t) { return Tick(); }
  bool OnFloat(const pomodoro::Place&, double) { return Tick(); }
  bool OnBool(const pomodoro::Place&, bool) { return Tick(); }
  bool OnDatetime(const pomodoro::Place&, const pomodoro::Datetime&) {
    return Tick();
  }
};

[[noreturn]] void Die(const char* what, const std::string& text) {
  fprintf(stderr, "%s\n--- output ---\n%s\n", what, text.c_str());
  abort();
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  const std::string_view input(reinterpret_cast<const char*>(data), size);
  tree::Document doc;
  tree::Builder builder(&doc);
  const pomodoro::Result r = pomodoro::Parse(input, builder);
  if (builder.contract_error) Die(builder.contract_error, "");
  if (!r) {
    if (r.line == 0 || r.column == 0 || r.message[0] == '\0') {
      Die("error without a position or message", "");
    }
    return 0;
  }

  // Count the events, then abort at one of them.
  AbortAt counter;
  counter.left = static_cast<size_t>(-1);
  pomodoro::Parse(input, counter);
  const size_t events = static_cast<size_t>(-1) - counter.left;
  if (events > 0) {
    AbortAt aborter;
    aborter.left = (size > 0 ? data[0] : 0) % events;
    if (pomodoro::Parse(input, aborter).error != pomodoro::Error::kAborted) {
      Die("abort not reported", "");
    }
  }

  for (bool ascii : {false, true}) {
    pomodoro::EmitOptions options;
    options.escape_non_ascii = ascii;
    std::string out;
    pomodoro::Emitter<> e(&out, options);
    if (!tree::EmitDocument(doc, &e)) Die(e.result().message, out);
    tree::Document again;
    tree::Builder rebuilder(&again);
    const pomodoro::Result r2 = pomodoro::Parse(out, rebuilder);
    if (!r2) Die(r2.message, out);
    if (!tree::Same(doc, again)) Die("round trip changed the data", out);
    std::string out2;
    pomodoro::Emitter<> e2(&out2, options);
    if (!tree::EmitDocument(again, &e2)) Die(e2.result().message, out2);
    if (out2 != out) Die("re-emitting changed the output", out2);
  }
  return 0;
}
