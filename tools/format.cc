// Reformats a YAML stream (a file or stdin) to stdout.
//
//   igname_format [--indent N] [--flat-sequences] [--ascii] [--no-yaml11]
//                 [--explicit-start] [--explicit-end] [file]

#include <igname/emitter.hpp>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

// Writes to a FILE*.
struct FileSink {
  FILE* file;
  bool Write(const char* data, size_t size) {
    return fwrite(data, 1, size, file) == size;
  }
};

int main(int argc, char** argv) {
  igname::EmitOptions options;
  const char* path = nullptr;
  for (int i = 1; i < argc; ++i) {
    if (!strcmp(argv[i], "--indent") && i + 1 < argc) {
      options.indent = atoi(argv[++i]);
    } else if (!strcmp(argv[i], "--flat-sequences")) {
      options.indent_sequences = false;
    } else if (!strcmp(argv[i], "--ascii")) {
      options.escape_non_ascii = true;
    } else if (!strcmp(argv[i], "--no-yaml11")) {
      options.quote_yaml11 = false;
    } else if (!strcmp(argv[i], "--explicit-start")) {
      options.explicit_document_start = true;
    } else if (!strcmp(argv[i], "--explicit-end")) {
      options.explicit_document_end = true;
    } else if (argv[i][0] == '-' && argv[i][1] != '\0') {
      fprintf(stderr,
              "usage: %s [--indent N] [--flat-sequences] [--ascii] "
              "[--no-yaml11] [--explicit-start] [--explicit-end] [file]\n",
              argv[0]);
      return 2;
    } else {
      path = argv[i];
    }
  }

  std::string input;
  FILE* f = path ? fopen(path, "rb") : stdin;
  if (!f) {
    perror(path);
    return 2;
  }
  char buf[65536];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) input.append(buf, n);
  if (f != stdin) fclose(f);

  igname::Emitter<FileSink> emitter(FileSink{stdout}, options);
  igname::Result result = igname::Parse(input, emitter);
  if (!result) {
    if (!emitter.result()) {
      fprintf(stderr, "error: %s\n", emitter.result().message);
    } else {
      fprintf(stderr, "error: %s at line %u, column %u\n", result.message,
              result.line, result.column);
    }
    return 1;
  }
  if (!emitter.Finish()) {
    fprintf(stderr, "error: %s\n", emitter.result().message);
    return 1;
  }
  return 0;
}
