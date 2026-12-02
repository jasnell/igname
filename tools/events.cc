// Prints the yaml-test-suite event stream for a YAML file (or stdin).
//
//   igname_events [file]

#include <igname/igname.hpp>

#include <cstdio>
#include <iostream>
#include <iterator>
#include <string>

#include "../test/event_printer.h"

int main(int argc, char** argv) {
  std::string input;
  FILE* f = argc > 1 ? fopen(argv[1], "rb") : stdin;
  if (!f) {
    perror(argv[1]);
    return 2;
  }
  char buf[65536];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) input.append(buf, n);
  if (f != stdin) fclose(f);
  EventPrinter printer;
  igname::Result result = igname::Parse(input, printer);
  fputs(printer.out.c_str(), stdout);
  if (!result) {
    fprintf(stderr, "error: %s at line %u, column %u\n", result.message,
            result.line, result.column);
    return 1;
  }
  return 0;
}
