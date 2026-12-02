// Runs the official YAML test suite (https://github.com/yaml/yaml-test-suite,
// "data" branch layout) against igname.
//
//   suite <suite-dir> [-v] [TEST-ID ...]
//
// For each test, the event stream produced by igname is compared with
// test.event; tests marked with an `error` file must fail to parse.

#include <igname/igname.hpp>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "event_printer.h"

namespace fs = std::filesystem;

static bool ReadFile(const fs::path& path, std::string* out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  std::ostringstream ss;
  ss << in.rdbuf();
  *out = ss.str();
  return true;
}

static bool IsTestId(const std::string& name) {
  if (name.size() != 4) return false;
  for (char c : name) {
    if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z'))) return false;
  }
  return true;
}

int main(int argc, char** argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: %s <suite-dir> [-v] [TEST-ID ...]\n", argv[0]);
    return 2;
  }
  const fs::path root = argv[1];
  bool verbose = false;
  std::set<std::string> only;
  for (int i = 2; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "-v") {
      verbose = true;
    } else {
      only.insert(arg);
    }
  }

  std::vector<std::pair<std::string, fs::path>> tests;
  for (const auto& entry : fs::directory_iterator(root)) {
    const std::string name = entry.path().filename().string();
    if (!entry.is_directory() || !IsTestId(name)) continue;
    if (fs::exists(entry.path() / "in.yaml")) {
      tests.emplace_back(name, entry.path());
    } else {
      for (const auto& sub : fs::directory_iterator(entry.path())) {
        if (sub.is_directory() && fs::exists(sub.path() / "in.yaml")) {
          tests.emplace_back(name + "/" + sub.path().filename().string(),
                             sub.path());
        }
      }
    }
  }
  std::sort(tests.begin(), tests.end());

  int passed = 0, failed = 0;
  std::vector<std::string> failures;
  for (const auto& [id, dir] : tests) {
    if (!only.empty() && !only.count(id) && !only.count(id.substr(0, 4))) {
      continue;
    }
    std::string input, expected, name;
    ReadFile(dir / "in.yaml", &input);
    ReadFile(dir / "===", &name);
    if (name.empty()) ReadFile(dir.parent_path() / "===", &name);
    while (!name.empty() && name.back() == '\n') name.pop_back();
    const bool expect_error = fs::exists(dir / "error");
    if (!expect_error) ReadFile(dir / "test.event", &expected);

    EventPrinter printer;
    igname::Result result = igname::Parse(input, printer);
    bool ok;
    if (expect_error) {
      ok = !result;
    } else {
      ok = result && printer.out == expected;
    }
    if (ok) {
      ++passed;
    } else {
      ++failed;
      failures.push_back(id + "  " + name);
      if (verbose) {
        printf("=== FAIL %s: %s\n--- input\n%s", id.c_str(), name.c_str(),
               input.c_str());
        if (expect_error) {
          printf("--- expected an error, got\n%s", printer.out.c_str());
        } else {
          if (!result) {
            printf("--- error: %s at %u:%u\n", result.message, result.line,
                   result.column);
          }
          printf("--- expected\n%s--- actual\n%s", expected.c_str(),
                 printer.out.c_str());
        }
      }
    }
  }
  for (const auto& f : failures) printf("FAIL %s\n", f.c_str());
  printf("passed %d, failed %d, total %d\n", passed, failed, passed + failed);
  return failed == 0 ? 0 : 1;
}
