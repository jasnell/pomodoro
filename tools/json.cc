// pomodoro_json: reads TOML (a file, or standard input) and writes it as the
// tagged JSON of toml-test (https://github.com/toml-lang/toml-test), so it
// works as a toml-test decoder.
//
// Exit status: 0 on success, 1 if the document is invalid, 2 on usage or I/O
// errors.

#include <cstdio>
#include <string>

#include "../test/tree.h"

int main(int argc, char** argv) {
  if (argc > 2) {
    fprintf(stderr, "usage: %s [file.toml]\n", argv[0]);
    return 2;
  }
  FILE* f = argc == 2 ? fopen(argv[1], "rb") : stdin;
  if (!f) {
    perror(argv[1]);
    return 2;
  }
  std::string input;
  char buf[65536];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) input.append(buf, n);
  if (f != stdin) fclose(f);

  tree::Document doc;
  tree::Builder builder(&doc);
  pomodoro::Result r = pomodoro::Parse(input, builder);
  if (builder.contract_error) {
    fprintf(stderr, "handler contract violated: %s\n", builder.contract_error);
    return 2;
  }
  if (!r) {
    fprintf(stderr, "%u:%u: %s\n", r.line, r.column, r.message);
    return 1;
  }
  std::string out;
  tree::AppendJson(&out, doc, 0);
  out.push_back('\n');
  fwrite(out.data(), 1, out.size(), stdout);
  return 0;
}
