// libFuzzer harness. Besides memory safety and undefined behavior (checked by
// the sanitizers), it verifies invariants of the event stream, and that every
// input that parses round-trips through the emitter: the output parses to
// the same canonical events and reformats to itself.
//
//   clang++ -std=c++20 -g -O1 -fsanitize=fuzzer,address,undefined \
//     -fno-exceptions -fno-rtti -Iinclude test/fuzz.cc -o fuzz
//   ./fuzz corpus/ test/yaml-test-suite/*/in.yaml

#include <igname/emitter.hpp>

#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <string>
#include <vector>

#include "canonical.h"
#include "printable.h"

namespace {

#define CHECK(x) \
  do {           \
    if (!(x)) abort(); \
  } while (0)

struct CheckingHandler : igname::BaseHandler {
  enum Kind : uint8_t { kStream, kDocument, kSequence, kMapping };
  std::vector<std::pair<Kind, size_t>> stack;  // kind, child count

  void Child() {
    CHECK(!stack.empty());
    CHECK(stack.back().first != kStream);
    if (stack.back().first == kDocument) CHECK(stack.back().second == 0);
    ++stack.back().second;
  }
  void Close(Kind kind) {
    CHECK(!stack.empty() && stack.back().first == kind);
    if (kind == kMapping) CHECK(stack.back().second % 2 == 0);
    if (kind == kDocument) CHECK(stack.back().second == 1);
    stack.pop_back();
  }
  void Check(const igname::NodeInfo& info) {
    CHECK(info.mark.line >= 1 && info.mark.column >= 1);
    for (char c : info.anchor) CHECK(c != ' ' && c != '\n' && c != ',');
  }

  bool OnStreamStart() {
    CHECK(stack.empty());
    stack.push_back({kStream, 0});
    return true;
  }
  bool OnStreamEnd() {
    Close(kStream);
    return true;
  }
  bool OnDocumentStart(bool) {
    CHECK(stack.size() == 1);
    stack.push_back({kDocument, 0});
    return true;
  }
  bool OnDocumentEnd(bool) {
    Close(kDocument);
    return true;
  }
  bool OnSequenceStart(igname::CollectionStyle, const igname::NodeInfo& info) {
    Check(info);
    Child();
    stack.push_back({kSequence, 0});
    return true;
  }
  bool OnSequenceEnd() {
    Close(kSequence);
    return true;
  }
  bool OnMappingStart(igname::CollectionStyle, const igname::NodeInfo& info) {
    Check(info);
    Child();
    stack.push_back({kMapping, 0});
    return true;
  }
  bool OnMappingEnd() {
    Close(kMapping);
    return true;
  }
  bool OnScalar(std::string_view value, igname::ScalarStyle style,
                const igname::NodeInfo& info) {
    Check(info);
    Child();
    igname::ScalarValue v;
    igname::ResolveScalar(value, style, info.tag, &v);
    return true;
  }
  bool OnAlias(std::string_view name, const igname::Mark&) {
    CHECK(!name.empty());
    Child();
    return true;
  }
};

void CheckRoundTrip(std::string_view input, uint8_t flags) {
  igname::EmitOptions options;
  options.indent = 1 + flags % 4;
  options.indent_sequences = flags & 0x10;
  options.escape_non_ascii = flags & 0x20;
  options.quote_yaml11 = flags & 0x40;
  options.explicit_document_end = flags & 0x80;
  std::string out;
  igname::Emitter<> e(&out, options);
  CHECK(igname::Parse(input, e) && e.Finish());
  Canonical expected, actual;
  CHECK(igname::Parse(input, expected));
  if (!igname::Parse(out, actual) || actual.out != expected.out) {
    fprintf(stderr, "--- output:\n%s--- expected:\n%s--- actual:\n%s",
            out.c_str(), expected.out.c_str(), actual.out.c_str());
    abort();
  }
  std::string again;
  igname::Emitter<> e2(&again, options);
  CHECK(igname::Parse(out, e2) && e2.Finish());
  if (again != out) {
    fprintf(stderr, "--- output:\n%s--- reformatted:\n%s", out.c_str(),
            again.c_str());
    abort();
  }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  std::string_view input(reinterpret_cast<const char*>(data), size);
  CheckingHandler handler;
  igname::ParseOptions options;
  options.max_depth = 64;
  igname::Result result = igname::Parse(input, handler, options);
  if (result) {
    CHECK(handler.stack.empty());
    CheckRoundTrip(input, size ? data[size - 1] : 0);
  } else {
    CHECK(result.line >= 1 && result.column >= 1);
    CHECK(result.message != nullptr && result.message[0] != '\0');
  }
  // Characters allowed only in quoted scalars: when the input is accepted,
  // replacing them with printable ones (in the UTF-8 text the parser sees)
  // changes nothing else.
  if (result) {
    std::string storage;
    std::string_view text;
    bool non_printable = false;
    igname::Result prepared;
    CHECK(igname::detail::PrepareInput(input, &storage, &text, &non_printable,
                                       &prepared));
    const std::string printable = MakePrintable(std::string(text));
    CHECK(non_printable == (printable != text));
    if (non_printable) {
      Canonical events, printable_events;
      igname::Parse(text, events, options);
      const igname::Result r =
          igname::Parse(printable, printable_events, options);
      CHECK(r);
      // (Escapes in quoted scalars can produce these characters too.)
      CHECK(MakePrintable(events.out) == MakePrintable(printable_events.out));
    }
  }
  return 0;
}
