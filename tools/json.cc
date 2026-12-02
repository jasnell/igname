// Converts YAML to JSON using the core schema, one JSON value per document
// per line. Used to check igname against the in.json files of the YAML test
// suite, and as an example of a value-building handler with anchor support.
//
//   igname_json [file]

#include <igname/igname.hpp>

#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

void AppendJsonString(std::string* out, std::string_view s) {
  out->push_back('"');
  for (unsigned char c : s) {
    switch (c) {
      case '"': *out += "\\\""; break;
      case '\\': *out += "\\\\"; break;
      case '\n': *out += "\\n"; break;
      case '\r': *out += "\\r"; break;
      case '\t': *out += "\\t"; break;
      case '\b': *out += "\\b"; break;
      case '\f': *out += "\\f"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          snprintf(buf, sizeof(buf), "\\u%04x", c);
          *out += buf;
        } else {
          out->push_back(static_cast<char>(c));
        }
    }
  }
  out->push_back('"');
}

struct JsonWriter : igname::BaseHandler {
  struct Frame {
    bool mapping;
    bool expect_key;
    size_t count;
    size_t start;  // output offset where this collection began
    std::string anchor;
  };
  std::string out;
  std::vector<Frame> stack;
  // Anchored nodes: their JSON text and, for scalars, the raw value (used
  // when an alias is a mapping key).
  std::unordered_map<std::string, std::pair<std::string, std::string>> anchors;
  bool failed = false;

  // Called before a value is written; returns true if it is a mapping key.
  bool BeginValue() {
    if (stack.empty()) return false;
    Frame& f = stack.back();
    if (f.mapping) {
      if (f.expect_key) {
        if (f.count++) out += ',';
        return true;
      }
      out += ':';
      return false;
    }
    if (f.count++) out += ',';
    return false;
  }
  void EndValue() {
    if (!stack.empty() && stack.back().mapping) {
      stack.back().expect_key = !stack.back().expect_key;
    }
    if (stack.empty()) out += '\n';
  }

  bool OnSequenceStart(igname::CollectionStyle, const igname::NodeInfo& info) {
    if (BeginValue()) return Unsupported();
    stack.push_back({false, false, 0, out.size(), std::string(info.anchor)});
    out += '[';
    return true;
  }
  bool OnMappingStart(igname::CollectionStyle, const igname::NodeInfo& info) {
    if (BeginValue()) return Unsupported();
    stack.push_back({true, true, 0, out.size(), std::string(info.anchor)});
    out += '{';
    return true;
  }
  bool EndCollection(char close) {
    out += close;
    Frame f = std::move(stack.back());
    stack.pop_back();
    if (!f.anchor.empty()) anchors[f.anchor] = {out.substr(f.start), ""};
    EndValue();
    return true;
  }
  bool OnSequenceEnd() { return EndCollection(']'); }
  bool OnMappingEnd() { return EndCollection('}'); }

  bool OnScalar(std::string_view value, igname::ScalarStyle style,
                const igname::NodeInfo& info) {
    const bool key = BeginValue();
    const size_t start = out.size();
    if (key) {
      AppendJsonString(&out, value);
    } else {
      igname::ScalarValue v;
      switch (igname::ResolveScalar(value, style, info.tag, &v)) {
        case igname::ResolveStatus::kInvalid:
          return Unsupported();
        case igname::ResolveStatus::kUnknownTag:
        case igname::ResolveStatus::kOk:
          break;
      }
      char buf[64];
      switch (v.kind) {
        case igname::ScalarKind::kNull: out += "null"; break;
        case igname::ScalarKind::kBool: out += v.boolean ? "true" : "false"; break;
        case igname::ScalarKind::kInt:
          if (v.overflow) {
            snprintf(buf, sizeof(buf), "%.17g", v.number);
          } else {
            snprintf(buf, sizeof(buf), "%" PRId64, v.integer);
          }
          out += buf;
          break;
        case igname::ScalarKind::kFloat:
          if (!std::isfinite(v.number)) return Unsupported();
          snprintf(buf, sizeof(buf), "%.17g", v.number);
          out += buf;
          break;
        case igname::ScalarKind::kString:
          AppendJsonString(&out, value);
          break;
      }
    }
    if (!info.anchor.empty()) {
      anchors[std::string(info.anchor)] = {out.substr(start),
                                           std::string(value)};
    }
    EndValue();
    return true;
  }

  bool OnAlias(std::string_view name, const igname::Mark&) {
    auto it = anchors.find(std::string(name));
    if (it == anchors.end()) return Unsupported();
    if (BeginValue()) {
      if (it->second.first.empty() || it->second.first[0] == '[' ||
          it->second.first[0] == '{') {
        return Unsupported();
      }
      AppendJsonString(&out, it->second.second);
    } else {
      out += it->second.first;
    }
    EndValue();
    return true;
  }

  bool Unsupported() {
    failed = true;
    return false;
  }
};

}  // namespace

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
  JsonWriter writer;
  igname::Result result = igname::Parse(input, writer);
  if (writer.failed) {
    fprintf(stderr, "not representable as JSON\n");
    return 3;
  }
  if (!result) {
    fprintf(stderr, "error: %s at line %u, column %u\n", result.message,
            result.line, result.column);
    return 1;
  }
  fputs(writer.out.c_str(), stdout);
  return 0;
}
