// Formats igname events in the yaml-test-suite event notation.

#ifndef IGNAME_TEST_EVENT_PRINTER_H_
#define IGNAME_TEST_EVENT_PRINTER_H_

#include <igname/igname.hpp>

#include <string>
#include <string_view>

struct EventPrinter : igname::BaseHandler {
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

  bool OnStreamStart() {
    out += "+STR\n";
    return true;
  }
  bool OnStreamEnd() {
    out += "-STR\n";
    return true;
  }
  bool OnDocumentStart(bool explicit_start) {
    out += explicit_start ? "+DOC ---\n" : "+DOC\n";
    return true;
  }
  bool OnDocumentEnd(bool explicit_end) {
    out += explicit_end ? "-DOC ...\n" : "-DOC\n";
    return true;
  }
  bool OnSequenceStart(igname::CollectionStyle style,
                       const igname::NodeInfo& info) {
    out += "+SEQ";
    if (style == igname::CollectionStyle::kFlow) out += " []";
    Props(info);
    out += '\n';
    return true;
  }
  bool OnSequenceEnd() {
    out += "-SEQ\n";
    return true;
  }
  bool OnMappingStart(igname::CollectionStyle style,
                      const igname::NodeInfo& info) {
    out += "+MAP";
    if (style == igname::CollectionStyle::kFlow) out += " {}";
    Props(info);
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
    out += ' ';
    switch (style) {
      case igname::ScalarStyle::kPlain: out += ':'; break;
      case igname::ScalarStyle::kSingleQuoted: out += '\''; break;
      case igname::ScalarStyle::kDoubleQuoted: out += '"'; break;
      case igname::ScalarStyle::kLiteral: out += '|'; break;
      case igname::ScalarStyle::kFolded: out += '>'; break;
    }
    for (char c : value) {
      switch (c) {
        case '\\': out += "\\\\"; break;
        case '\0': out += "\\0"; break;
        case '\a': out += "\\a"; break;
        case '\b': out += "\\b"; break;
        case '\t': out += "\\t"; break;
        case '\n': out += "\\n"; break;
        case '\v': out += "\\v"; break;
        case '\f': out += "\\f"; break;
        case '\r': out += "\\r"; break;
        case '\x1B': out += "\\e"; break;
        default: out += c;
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

#endif  // IGNAME_TEST_EVENT_PRINTER_H_
