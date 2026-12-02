// A handler that prints a canonical event stream, for checking that emitted
// YAML reads back as the input did.

#ifndef IGNAME_TEST_CANONICAL_H_
#define IGNAME_TEST_CANONICAL_H_

#include <igname/igname.hpp>

#include <string>

// The event stream with the details an emitter may change removed: scalar
// styles (only the core schema type matters), collection styles, document
// markers. Untagged empty plain scalars (null) are written as "null".
struct Canonical : igname::BaseHandler {
  std::string out;
  void Props(const igname::NodeInfo& info) {
    if (!info.anchor.empty()) {
      out += " &";
      out += info.anchor;
    }
    if (!info.tag.empty()) {
      out += " <";
      out += info.tag;
      out += '>';
    }
  }
  bool OnDocumentStart(bool) {
    out += "+DOC\n";
    return true;
  }
  bool OnDocumentEnd(bool) {
    out += "-DOC\n";
    return true;
  }
  bool OnSequenceStart(igname::CollectionStyle, const igname::NodeInfo& i) {
    out += "+SEQ";
    Props(i);
    out += '\n';
    return true;
  }
  bool OnSequenceEnd() {
    out += "-SEQ\n";
    return true;
  }
  bool OnMappingStart(igname::CollectionStyle, const igname::NodeInfo& i) {
    out += "+MAP";
    Props(i);
    out += '\n';
    return true;
  }
  bool OnMappingEnd() {
    out += "-MAP\n";
    return true;
  }
  bool OnScalar(std::string_view value, igname::ScalarStyle style,
                const igname::NodeInfo& info) {
    out += "=VAL";
    Props(info);
    // Untagged plain scalars that are strings under the core schema may be
    // written quoted (multi-line plain scalars, for example).
    const bool plain =
        style == igname::ScalarStyle::kPlain && info.tag.empty() &&
        igname::ResolvePlainScalar(value).kind != igname::ScalarKind::kString;
    out += plain ? " :" : " '";
    if (plain && value.empty()) value = "null";
    for (char c : value) {
      if (c == '\n') {
        out += "\\n";
      } else if (c == '\\') {
        out += "\\\\";
      } else {
        out += c;
      }
    }
    out += '\n';
    return true;
  }
  bool OnAlias(std::string_view name, const igname::Mark&) {
    out += "=ALI *";
    out += name;
    out += '\n';
    return true;
  }
};

#endif  // IGNAME_TEST_CANONICAL_H_
