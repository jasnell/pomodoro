// pomodoro_format: reformats TOML (a file, or standard input) to standard
// output. Comments and the original layout are not preserved; keys keep
// their order, except that each table's plain values come before its
// sub-tables.
//
// Options: --ascii escapes non-ASCII characters.
// Exit status: 0 on success, 1 if the document is invalid, 2 on usage or I/O
// errors.

#include <cstdio>
#include <cstring>
#include <string>

#include "../test/emit_tree.h"

int main(int argc, char** argv) {
  pomodoro::EmitOptions options;
  const char* path = nullptr;
  for (int i = 1; i < argc; ++i) {
    if (strcmp(argv[i], "--ascii") == 0) {
      options.escape_non_ascii = true;
    } else if (!path) {
      path = argv[i];
    } else {
      fprintf(stderr, "usage: %s [--ascii] [file.toml]\n", argv[0]);
      return 2;
    }
  }
  FILE* f = path ? fopen(path, "rb") : stdin;
  if (!f) {
    perror(path);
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
  if (!r) {
    fprintf(stderr, "%u:%u: %s\n", r.line, r.column, r.message);
    return 1;
  }
  std::string out;
  pomodoro::Emitter<> e(&out, options);
  if (!tree::EmitDocument(doc, &e)) {
    fprintf(stderr, "emit failed: %s\n", e.result().message);
    return 2;
  }
  fwrite(out.data(), 1, out.size(), stdout);
  return 0;
}
