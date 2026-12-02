// libFuzzer harness. Besides memory safety and undefined behavior (checked by
// the sanitizers), it verifies invariants of the event stream.
//
//   clang++ -std=c++20 -g -O1 -fsanitize=fuzzer,address,undefined \
//     -fno-exceptions -fno-rtti -Iinclude test/fuzz.cc -o fuzz
//   ./fuzz corpus/ test/yaml-test-suite/*/in.yaml

#include <igname/igname.hpp>

#include <cstdint>
#include <cstdlib>
#include <vector>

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

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  std::string_view input(reinterpret_cast<const char*>(data), size);
  CheckingHandler handler;
  igname::ParseOptions options;
  options.max_depth = 64;
  igname::Result result = igname::Parse(input, handler, options);
  if (result) {
    CHECK(handler.stack.empty());
  } else {
    CHECK(result.line >= 1 && result.column >= 1);
    CHECK(result.message != nullptr && result.message[0] != '\0');
  }
  return 0;
}
