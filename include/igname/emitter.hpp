// igname -- YAML 1.2 emitter.
//
// SPDX-License-Identifier: MIT
//
// The emitter is the counterpart of the event parser: the caller pushes
// events (begin/end collection, scalars, aliases) and the emitter writes YAML
// text, choosing quoting, scalar styles and layout. No tree is built.
//
//   std::string out;
//   igname::Emitter<> e(&out);  // or Emitter<MySink> e(MySink(...))
//   e.BeginMapping();
//   e.String("name");  e.String("app");
//   e.String("ports"); e.BeginSequence(); e.Int(80); e.EndSequence();
//   e.EndMapping();
//   if (!e.Finish()) { /* e.result().message */ }
//
// Guarantees:
//  * The output is UTF-8 and parses back (with any YAML 1.2 parser) to the
//    same structure. Scalars written with String() read back as strings under
//    the core schema; Null/Bool/Int/Double read back as those types.
//  * No exceptions. Misuse (a value without a key, unbalanced End calls,
//    invalid UTF-8, ...) sets an error, after which every call returns false
//    and nothing more is written.
//  * The emitter is also a parser handler, so igname::Parse(input, emitter)
//    reformats a YAML stream. Plain scalars from the parser stay plain, so
//    their core schema type is preserved.
//
// Style rules: strings are written plain when that is unambiguous, otherwise
// single-quoted, as a literal block scalar (|) when they span lines, or
// double-quoted when they need escapes. Collections are block style unless
// flow style is requested (or they are empty, or nested in a flow
// collection). Long lines are never folded.

#ifndef IGNAME_EMITTER_HPP_
#define IGNAME_EMITTER_HPP_

#include "igname.hpp"

#include <charconv>
#include <cstdio>
#include <cstring>
#include <memory>
#include <type_traits>
#include <vector>

namespace igname {

struct EmitOptions {
  // Spaces per indentation level, 1 to 9.
  int indent = 2;
  // Indent block sequences that are mapping values ("key:\n  - a") rather
  // than aligning them with the key ("key:\n- a").
  bool indent_sequences = true;
  // Write non-ASCII characters in scalars as escapes (in double quotes), so
  // that the output is pure ASCII. Anchors are not affected.
  bool escape_non_ascii = false;
  // Also quote strings that a YAML 1.1 parser would read as another type
  // (yes, no, on, off, 0755, 1:20, 2001-12-14, ...). Recommended for
  // interoperability; it only adds quotes.
  bool quote_yaml11 = true;
  // Always start documents with "---" / end them with "...".
  bool explicit_document_start = false;
  bool explicit_document_end = false;
  // Maximum nesting depth of collections.
  uint32_t max_depth = 512;
};

enum class EmitError : uint8_t {
  kNone = 0,
  kInvalidState,     // the call is not valid here (e.g. EndMapping after a key)
  kInvalidUtf8,      // a string or anchor is not valid UTF-8
  kInvalidArgument,  // e.g. an empty anchor, or RawScalar text that is unsafe
  kDepthExceeded,    // nesting exceeded EmitOptions::max_depth
  kSinkFailed,       // the sink's Write() returned false
};

struct EmitResult {
  EmitError error = EmitError::kNone;
  const char* message = "";  // static string, never null
  explicit operator bool() const { return error == EmitError::kNone; }
};

// Node properties for emitting. `tag` is a full tag ("tag:yaml.org,2002:str",
// "!local", "!" for the non-specific tag); it is written in shorthand form
// where possible.
struct Properties {
  std::string_view anchor;
  std::string_view tag;
};

// Appends the output to a std::string.
class StringSink {
 public:
  explicit StringSink(std::string* out) : out_(out) {}
  bool Write(const char* data, size_t size) {
    out_->append(data, size);
    return true;
  }

 private:
  std::string* out_;
};

namespace detail {

// What a string looks like, for choosing a scalar style.
struct StringAnalysis {
  bool plain_block = true;  // may be a plain scalar in block context
  bool plain_flow = true;   // may be a plain scalar in flow context
  bool newline = false;     // contains a line break
  bool escape = false;      // contains characters that must be escaped
  bool non_ascii = false;
};

// Bytes that need a closer look when analyzing a string: controls, line
// breaks, ':', '#', flow indicators, DEL and non-ASCII.
inline constexpr struct SpecialTable {
  bool v[256] = {};
  constexpr SpecialTable() {
    for (int c = 0; c < 0x20; ++c) v[c] = c != '\t';
    for (int c = 0x7F; c < 256; ++c) v[c] = true;
    for (char c : {':', '#', ',', '[', ']', '{', '}'}) {
      v[static_cast<uint8_t>(c)] = true;
    }
  }
} kSpecial;

inline StringAnalysis AnalyzeString(std::string_view s) {
  StringAnalysis a;
  const size_t n = s.size();
  if (n == 0) {
    a.plain_block = a.plain_flow = false;
    return a;
  }
  const char first = s[0];
  if (IsWhite(first) || IsWhite(s[n - 1]) || s[n - 1] == ':') {
    a.plain_block = a.plain_flow = false;
  } else if (Has(first, kIndicator)) {
    // '-', '?' and ':' may start a plain scalar if a non-space follows.
    if ((first == '-' || first == '?' || first == ':') && n > 1 &&
        !IsWhite(s[1]) && s[1] != '\n') {
      if (IsFlowIndicator(s[1])) a.plain_flow = false;
    } else {
      a.plain_block = a.plain_flow = false;
    }
  }
  // Document markers, and the YAML 1.1 merge key "<<".
  if ((first == '-' || first == '.') && n >= 3 && s[1] == first &&
      s[2] == first) {
    a.plain_block = a.plain_flow = false;
  }
  if (n == 2 && first == '<' && s[1] == '<') {
    a.plain_block = a.plain_flow = false;
  }
  const auto* p = reinterpret_cast<const uint8_t*>(s.data());
  for (size_t i = 0; i < n; ++i) {
    // Skip 8 bytes at a time while none can be special. The mask may flag
    // extra bytes (tab, controls); the byte loop below sorts those out.
    while (n - i >= 8) {
      const uint64_t w = LoadWord(s.data() + i);
      // Setting bit 5 maps '[' to '{' and ']' to '}'; the other bytes it
      // maps onto ':', '#', ',', '{' or '}' are controls, special anyway.
      const uint64_t v = w | (kOnes * 0x20);
      const uint64_t m = (w & kHighs) | ((w - kOnes * 0x20) & ~w & kHighs) |
                         MatchByte(w, '\x7F') | MatchByte(v, ':') |
                         MatchByte(v, '#') | MatchByte(v, ',') |
                         MatchByte(v, '{') | MatchByte(v, '}');
      if (m) {
        i += static_cast<size_t>(FirstByte(m));
        break;
      }
      i += 8;
    }
    while (i < n && !kSpecial.v[p[i]]) ++i;
    if (i == n) break;
    const uint8_t c = p[i];
    if (c < 0x80) {
      if (c == '\n') {
        a.newline = true;
        a.plain_block = a.plain_flow = false;
      } else if (c < 0x20 || c == 0x7F) {
        a.escape = true;
        a.plain_block = a.plain_flow = false;
      } else if (c == ':') {
        const char next = i + 1 < n ? s[i + 1] : '\0';
        if (next == ' ' || next == '\t') {
          a.plain_block = a.plain_flow = false;
        } else if (IsFlowIndicator(next)) {
          a.plain_flow = false;
        }
      } else if (c == '#') {
        if (i > 0 && IsWhite(s[i - 1])) a.plain_block = a.plain_flow = false;
      } else {  // a flow indicator
        a.plain_flow = false;
      }
      continue;
    }
    a.non_ascii = true;
    const uint8_t c1 = i + 1 < n ? p[i + 1] : 0;
    const uint8_t c2 = i + 2 < n ? p[i + 2] : 0;
    // C1 controls (including NEL), LS/PS (line breaks in YAML 1.1), BOM and
    // the noncharacters U+FFFE/U+FFFF.
    if ((c == 0xC2 && c1 <= 0x9F) ||
        (c == 0xE2 && c1 == 0x80 && (c2 == 0xA8 || c2 == 0xA9)) ||
        (c == 0xEF && ((c1 == 0xBB && c2 == 0xBF) ||
                       (c1 == 0xBF && (c2 == 0xBE || c2 == 0xBF))))) {
      a.escape = true;
      a.plain_block = a.plain_flow = false;
    }
  }
  return a;
}

// True if a YAML 1.1 parser would resolve `s` to something other than a
// string (booleans like yes/on, and number- or date-like text). Errs on the
// side of quoting.
inline bool IsYaml11Ambiguous(std::string_view s) {
  if (s.empty()) return false;
  // YAML 1.1 booleans: y, yes, n, no, on, off in lower, title and upper case.
  if (s.size() <= 3) {
    const auto is = [&](std::string_view w) {
      return s == w;
    };
    switch (s[0]) {
      case 'y':
      case 'Y':
        if (s.size() == 1 || is("yes") || is("Yes") || is("YES")) return true;
        break;
      case 'n':
      case 'N':
        if (s.size() == 1 || is("no") || is("No") || is("NO")) return true;
        break;
      case 'o':
      case 'O':
        if (is("on") || is("On") || is("ON") || is("off") || is("Off") ||
            is("OFF")) {
          return true;
        }
        break;
      default:
        break;
    }
  }
  const auto digit = [](char c) { return c >= '0' && c <= '9'; };
  const char c0 = s[0];
  if (!(digit(c0) ||
        ((c0 == '-' || c0 == '+' || c0 == '.') && s.size() > 1 &&
         (digit(s[1]) || s[1] == '.')))) {
    return false;
  }
  // Timestamps may contain spaces ("2001-12-14 21:59:43.10 -5").
  if (s.size() >= 5 && digit(s[0]) && digit(s[1]) && digit(s[2]) &&
      digit(s[3]) && s[4] == '-') {
    return true;
  }
  for (char c : s) {
    if (!(Has(c, kWordChar) || c == '_' || c == '.' || c == ':' ||
          c == '+')) {
      return false;
    }
  }
  return true;
}

inline void FormatDouble(double v, std::string* out) {
  if (std::isnan(v)) {
    out->append(".nan");
    return;
  }
  if (std::isinf(v)) {
    out->append(v < 0 ? "-.inf" : ".inf");
    return;
  }
  char buf[64];
  size_t len = 0;
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L && \
    !defined(IGNAME_NO_FROM_CHARS)
  auto r = std::to_chars(buf, buf + sizeof(buf), v);  // shortest round trip
  len = static_cast<size_t>(r.ptr - buf);
#else
  // Shortest of %.15g..%.17g that reads back as the same value.
  for (int precision = 15; precision <= 17; ++precision) {
    len = static_cast<size_t>(
        snprintf(buf, sizeof(buf), "%.*g", precision, v));
    for (size_t i = 0; i < len; ++i) {
      if (buf[i] == ',') buf[i] = '.';  // locales with a decimal comma
    }
    double back;
    if (ParseDouble(std::string_view(buf, len), &back) && back == v) break;
  }
#endif
  out->append(buf, len);
  // Integral values need a fraction to read back as floats.
  bool integral = true;
  for (size_t i = 0; i < len; ++i) {
    if (!(buf[i] == '-' || (buf[i] >= '0' && buf[i] <= '9'))) {
      integral = false;
      break;
    }
  }
  if (integral) out->append(".0");
}

}  // namespace detail

template <typename Sink = StringSink>
class Emitter {
 public:
  explicit Emitter(Sink sink, const EmitOptions& options = {})
      : sink_(std::move(sink)), options_(options) {
    if (options_.indent < 1) options_.indent = 1;
    if (options_.indent > 9) options_.indent = 9;
  }
  // Appends to `out` (with the default StringSink).
  template <typename S = Sink,
            typename = std::enable_if_t<std::is_same_v<S, StringSink>>>
  explicit Emitter(std::string* out, const EmitOptions& options = {})
      : Emitter(StringSink(out), options) {}

  Emitter(const Emitter&) = delete;
  Emitter& operator=(const Emitter&) = delete;

  // Documents. BeginDocument/EndDocument are optional for a single document:
  // a node at the top level starts one implicitly, and another top-level
  // node after it starts the next.
  bool BeginDocument() {
    if (!ok_) return false;
    if (!stack_.empty()) {
      if (stack_.size() != 1 || stack_[0].count == 0) {
        return Error(EmitError::kInvalidState, "document is not complete");
      }
      if (!EndDocument()) return false;
    }
    return StartDocument(true);
  }

  bool EndDocument() {
    if (!ok_) return false;
    if (stack_.size() != 1) {
      return Error(EmitError::kInvalidState, "no complete document to end");
    }
    if (stack_[0].count == 0) {
      return Error(EmitError::kInvalidState, "document has no content");
    }
    if (options_.explicit_document_end) {
      if (line_has_content_) Newline(0);
      Text("...");
    }
    stack_.pop_back();
    return ok_;
  }

  bool BeginSequence(CollectionStyle style = CollectionStyle::kBlock,
                     const Properties& props = {}) {
    return BeginCollection(false, style, props);
  }
  bool EndSequence() { return EndCollection(false); }
  bool BeginMapping(CollectionStyle style = CollectionStyle::kBlock,
                    const Properties& props = {}) {
    return BeginCollection(true, style, props);
  }
  bool EndMapping() { return EndCollection(true); }

  bool Null(const Properties& props = {}) {
    return Scalar("null", Mode::kTrusted, props);
  }
  bool Bool(bool value, const Properties& props = {}) {
    return Scalar(value ? "true" : "false", Mode::kTrusted, props);
  }
  bool Int(int64_t value, const Properties& props = {}) {
    char buf[24];
    auto r = std::to_chars(buf, buf + sizeof(buf), value);
    return Scalar(std::string_view(buf, r.ptr - buf), Mode::kTrusted, props);
  }
  bool Double(double value, const Properties& props = {}) {
    number_.clear();
    detail::FormatDouble(value, &number_);
    return Scalar(number_, Mode::kTrusted, props);
  }
  // A string. It reads back as a string under the core schema.
  bool String(std::string_view value, const Properties& props = {}) {
    return Scalar(value, Mode::kString, props);
  }
  // Text written as a plain scalar, for example the digits of an integer
  // that does not fit in int64_t. Fails if the text cannot be plain.
  bool RawScalar(std::string_view text, const Properties& props = {}) {
    return Scalar(text, Mode::kRaw, props);
  }
  bool Alias(std::string_view anchor) {
    if (!ok_ || !CheckAnchor(anchor)) return false;
    Frame* f;
    if (!Prepare(&f)) return false;
    alias_text_.assign("*");
    alias_text_.append(anchor);
    if (IsKeyPosition(*f)) {
      if (!KeyPrefix(*f)) return false;
      if (alias_text_.size() > kMaxImplicitKey) {
        Indicator("?");
        f->explicit_key = true;
      } else {
        f->key_alias = true;
      }
      Text(alias_text_);
      return NodeDone();
    }
    Slot slot;
    if (!PlaceValue(*f, &slot)) return false;
    Text(alias_text_);
    return NodeDone();
  }

  // Ends the stream: closes the current document and flushes the output.
  // Returns false (see result()) if the stream is incomplete or an error
  // occurred.
  bool Finish() {
    if (!ok_) return false;
    if (!stack_.empty()) {
      if (stack_.size() != 1 || stack_[0].count == 0) {
        return Error(EmitError::kInvalidState,
                     "unclosed collection or empty document");
      }
      if (!EndDocument()) return false;
    }
    if (line_has_content_) {
      Put('\n');
      line_has_content_ = false;
    }
    FlushBuffer();
    return ok_;
  }

  const EmitResult& result() const { return result_; }
  // True if everything written so far is ASCII (useful for creating a
  // one-byte string from the output).
  bool ascii_only() const { return ascii_only_; }

  // --- Parser handler interface ---------------------------------------------

  bool OnStreamStart() { return ok_; }
  bool OnStreamEnd() { return ok_; }
  bool OnDocumentStart(bool) { return BeginDocument(); }
  bool OnDocumentEnd(bool) { return EndDocument(); }
  bool OnSequenceStart(CollectionStyle style, const NodeInfo& info) {
    return BeginSequence(style, {info.anchor, info.tag});
  }
  bool OnSequenceEnd() { return EndSequence(); }
  bool OnMappingStart(CollectionStyle style, const NodeInfo& info) {
    return BeginMapping(style, {info.anchor, info.tag});
  }
  bool OnMappingEnd() { return EndMapping(); }
  bool OnScalar(std::string_view value, ScalarStyle style,
                const NodeInfo& info) {
    const Properties props{info.anchor, info.tag};
    if (style != ScalarStyle::kPlain) return Scalar(value, Mode::kString, props);
    if (!info.tag.empty()) return Scalar(value, Mode::kTagged, props);
    if (value.empty()) return Scalar("null", Mode::kTrusted, props);
    return Scalar(value, Mode::kPlainEvent, props);
  }
  bool OnAlias(std::string_view name, const Mark&) { return Alias(name); }

 private:
  // Longest implicit key written, in bytes (the specification's limit is
  // 1024 characters).
  static constexpr size_t kMaxImplicitKey = 1024;

  enum class Kind : uint8_t {
    kDocument,
    kBlockSequence,
    kBlockMapping,
    kFlowSequence,
    kFlowMapping
  };

  struct Frame {
    Kind kind;
    int indent = 0;             // block: column of the entries or keys
    size_t count = 0;           // children written (mappings: keys + values)
    bool inline_start = false;  // block: the first entry continues the line
    bool explicit_key = false;  // mapping: the current key used "?"
    bool key_alias = false;     // mapping: the current key is an alias
    bool explicit_begin = false;  // document: started by BeginDocument
  };

  // Where a node is being written.
  struct Slot {
    bool flow = false;            // inside a flow collection
    bool key = false;             // an implicit mapping key
    bool compact = false;         // a block collection may continue the line
    bool implicit_value = false;  // the value of an implicit key
    bool root = false;
    int n = -1;                   // indentation of the parent block node
  };

  enum class Mode : uint8_t {
    kTrusted,     // known-safe plain text (null, true, 12, 1.5)
    kString,      // a string: quote if it would read back as another type
    kPlainEvent,  // a plain scalar from the parser: stay plain if possible
    kTagged,      // a tagged scalar: the tag decides the type
    kRaw,         // must be written plain
  };

  // --- Output ---------------------------------------------------------------
  //
  // Output goes to a buffer that grows to kMaxBuffer and is then written to
  // the sink, so that the many small writes are cheap and the sink sees
  // large chunks. Writes larger than half the buffer go to the sink
  // directly (after what is buffered).

  static constexpr size_t kMaxBuffer = 64 << 10;

  // Copies n bytes. Short copies (most scalars and indentation) use
  // overlapping fixed-size moves instead of a call to memcpy.
  static void Copy(char* d, const char* s, size_t n) {
    if (n >= 16) {
      memcpy(d, s, n);
    } else if (n >= 8) {
      uint64_t a, b;
      memcpy(&a, s, 8);
      memcpy(&b, s + n - 8, 8);
      memcpy(d, &a, 8);
      memcpy(d + n - 8, &b, 8);
    } else if (n >= 4) {
      uint32_t a, b;
      memcpy(&a, s, 4);
      memcpy(&b, s + n - 4, 4);
      memcpy(d, &a, 4);
      memcpy(d + n - 4, &b, 4);
    } else if (n > 0) {
      d[0] = s[0];
      d[n / 2] = s[n / 2];
      d[n - 1] = s[n - 1];
    }
  }

  static constexpr char kSpaces[] =
      "                                                                ";
  static constexpr size_t kMaxSpaces = sizeof(kSpaces) - 1;  // 64

  // Returns space for n <= kMaxBuffer bytes at out_len_.
  char* Room(size_t n) {
    if (out_cap_ - out_len_ < n) MakeRoom(n);
    return out_.get() + out_len_;
  }

  void MakeRoom(size_t n) {
    if (out_len_ + n > kMaxBuffer) FlushBuffer();
    if (out_cap_ - out_len_ >= n) return;
    size_t cap = out_cap_ < 4096 ? 4096 : out_cap_ * 2;
    while (cap < out_len_ + n) cap *= 2;
    if (cap > kMaxBuffer) cap = kMaxBuffer;
    std::unique_ptr<char[]> grown(new char[cap]);
    if (out_len_ > 0) memcpy(grown.get(), out_.get(), out_len_);
    out_ = std::move(grown);
    out_cap_ = cap;
  }

  // Writes the buffer to the sink. After an error, output is discarded.
  void FlushBuffer() {
    if (out_len_ > 0 && ok_ && !sink_.Write(out_.get(), out_len_)) {
      Error(EmitError::kSinkFailed, "sink write failed");
    }
    out_len_ = 0;
  }

  void Put(char c) {
    *Room(1) = c;
    ++out_len_;
  }

  void PutRepeated(char c, size_t n) {
    while (n > 0) {
      const size_t k = n < kMaxBuffer ? n : kMaxBuffer;
      memset(Room(k), c, k);
      out_len_ += k;
      n -= k;
    }
  }

  void PutBytes(const char* data, size_t n) {
    if (n == 0) return;
    if (n > kMaxBuffer / 2) {
      FlushBuffer();
      if (ok_ && !sink_.Write(data, n)) {
        Error(EmitError::kSinkFailed, "sink write failed");
      }
      return;
    }
    memcpy(Room(n), data, n);
    out_len_ += n;
  }

  void Newline(int indent) {
    const auto n = static_cast<size_t>(indent);
    char* d = Room(n + 1);
    d[0] = '\n';
    if (n <= kMaxSpaces) {
      Copy(d + 1, kSpaces, n);
    } else {
      memset(d + 1, ' ', n);
    }
    out_len_ += n + 1;
    column_ = indent;
    line_has_content_ = false;
    pending_space_ = false;
  }

  // Moves to a fresh line at `indent`, unless the current line is empty.
  void LineFor(int indent) {
    if (line_has_content_) {
      Newline(indent);
    } else if (column_ < indent) {
      PutRepeated(' ', static_cast<size_t>(indent - column_));
      column_ = indent;
    }
  }

  void Text(std::string_view s) {
    const size_t n = s.size();
    const size_t space = pending_space_ ? 1 : 0;
    if (out_cap_ - out_len_ >= n + space && n > 0) {  // the common case
      char* d = out_.get() + out_len_;
      if (space) *d++ = ' ';
      Copy(d, s.data(), n);
      out_len_ += n + space;
    } else {
      if (space) Put(' ');
      PutBytes(s.data(), n);
    }
    column_ += static_cast<int>(n + space);
    pending_space_ = false;
    line_has_content_ = true;
  }

  void Indicator(std::string_view s) {
    Text(s);
    pending_space_ = true;
  }

  bool Error(EmitError error, const char* message) {
    if (ok_) {
      ok_ = false;
      result_.error = error;
      result_.message = message;
    }
    return false;
  }

  // --- Structure ------------------------------------------------------------

  bool StartDocument(bool explicit_begin) {
    if (documents_ > 0 || options_.explicit_document_start) {
      if (line_has_content_) Newline(0);
      Indicator("---");
    }
    ++documents_;
    Frame f;
    f.kind = Kind::kDocument;
    f.explicit_begin = explicit_begin;
    stack_.push_back(f);
    return true;
  }

  // Checks that a node may be written and returns its parent frame.
  bool Prepare(Frame** parent) {
    if (stack_.empty()) {
      if (!StartDocument(false)) return false;
    } else if (stack_.size() == 1 && stack_[0].count > 0) {
      if (stack_[0].explicit_begin) {
        return Error(EmitError::kInvalidState,
                     "the document already has a root node");
      }
      if (!EndDocument() || !StartDocument(false)) return false;
    }
    *parent = &stack_.back();
    return true;
  }

  static bool IsKeyPosition(const Frame& f) {
    return (f.kind == Kind::kBlockMapping || f.kind == Kind::kFlowMapping) &&
           f.count % 2 == 0;
  }

  // Writes what precedes a mapping key.
  bool KeyPrefix(Frame& f) {
    if (f.kind == Kind::kFlowMapping) {
      if (f.count > 0) Indicator(",");
    } else if (f.count > 0 || !f.inline_start) {
      LineFor(f.indent);
    }
    f.key_alias = false;
    f.explicit_key = false;
    return true;
  }

  // Writes what precedes a node that is not a mapping key, and describes the
  // position.
  bool PlaceValue(Frame& f, Slot* slot) {
    switch (f.kind) {
      case Kind::kDocument:
        slot->root = true;
        slot->compact = !line_has_content_;
        break;
      case Kind::kBlockSequence:
        if (f.count > 0 || !f.inline_start) LineFor(f.indent);
        Indicator("-");
        slot->n = f.indent;
        slot->compact = true;
        break;
      case Kind::kBlockMapping:
        slot->n = f.indent;
        if (f.explicit_key) {
          LineFor(f.indent);
          Indicator(":");
          slot->compact = true;
        } else {
          Text(f.key_alias ? " :" : ":");
          pending_space_ = true;
          slot->implicit_value = true;
        }
        break;
      case Kind::kFlowSequence:
        if (f.count > 0) Indicator(",");
        slot->flow = true;
        break;
      case Kind::kFlowMapping:
        Text(f.key_alias ? " :" : ":");
        pending_space_ = true;
        slot->flow = true;
        break;
    }
    return true;
  }

  // Updates the parent after a complete node.
  bool NodeDone() {
    Frame& f = stack_.back();
    ++f.count;
    if ((f.kind == Kind::kBlockMapping || f.kind == Kind::kFlowMapping) &&
        f.count % 2 == 0) {
      f.explicit_key = false;
      f.key_alias = false;
    }
    return ok_;
  }

  bool BeginCollection(bool mapping, CollectionStyle style,
                       const Properties& props) {
    if (!ok_ || !CheckProperties(props)) return false;
    if (stack_.size() > options_.max_depth) {
      return Error(EmitError::kDepthExceeded, "maximum depth exceeded");
    }
    Frame* parent;
    if (!Prepare(&parent)) return false;
    Slot slot;
    if (IsKeyPosition(*parent)) {
      // Collections as keys use the explicit "? key" form.
      KeyPrefix(*parent);
      Indicator("?");
      parent->explicit_key = true;
      slot.n = parent->indent;
      slot.compact = true;
      slot.flow = parent->kind == Kind::kFlowMapping;
    } else if (!PlaceValue(*parent, &slot)) {
      return false;
    }
    const bool has_props = WriteProperties(props);
    Frame f;
    if (slot.flow || style == CollectionStyle::kFlow) {
      f.kind = mapping ? Kind::kFlowMapping : Kind::kFlowSequence;
      Text(mapping ? "{" : "[");
    } else {
      f.kind = mapping ? Kind::kBlockMapping : Kind::kBlockSequence;
      if (slot.root) {
        f.indent = 0;
        f.inline_start = !line_has_content_;
      } else if (slot.compact && !has_props) {
        f.indent = column_ + (pending_space_ ? 1 : 0);
        f.inline_start = true;
      } else if (slot.implicit_value && !mapping &&
                 !options_.indent_sequences) {
        f.indent = slot.n;
      } else {
        f.indent = slot.n + options_.indent;
      }
    }
    stack_.push_back(f);
    return true;
  }

  bool EndCollection(bool mapping) {
    if (!ok_) return false;
    if (stack_.size() < 2) {
      return Error(EmitError::kInvalidState, "no collection to end");
    }
    Frame& f = stack_.back();
    const bool is_mapping =
        f.kind == Kind::kBlockMapping || f.kind == Kind::kFlowMapping;
    if (is_mapping != mapping) {
      return Error(EmitError::kInvalidState,
                   mapping ? "EndMapping inside a sequence"
                           : "EndSequence inside a mapping");
    }
    if (is_mapping && f.count % 2 != 0) {
      return Error(EmitError::kInvalidState, "mapping key without a value");
    }
    if (f.kind == Kind::kFlowSequence) {
      Text("]");
    } else if (f.kind == Kind::kFlowMapping) {
      Text("}");
    } else if (f.count == 0) {
      // Block collections cannot be empty.
      Text(mapping ? "{}" : "[]");
    }
    stack_.pop_back();
    return NodeDone();
  }

  // --- Properties -----------------------------------------------------------

  bool CheckUtf8(std::string_view s) {
    for (char c : s) {
      if (static_cast<uint8_t>(c) >= 0x80) {
        if (detail::ValidateUtf8(s.data(), s.size()) != s.size()) {
          return Error(EmitError::kInvalidUtf8, "invalid UTF-8");
        }
        ascii_only_ = false;
        break;
      }
    }
    return true;
  }

  bool CheckAnchor(std::string_view anchor) {
    if (anchor.empty()) {
      return Error(EmitError::kInvalidArgument, "empty anchor");
    }
    for (char c : anchor) {
      if (detail::Has(c, detail::kAnchorStop) ||
          static_cast<uint8_t>(c) < 0x20) {
        return Error(EmitError::kInvalidArgument,
                     "invalid character in an anchor");
      }
    }
    return CheckUtf8(anchor);
  }

  // Tags may hold any bytes (they are URIs, and the parser decodes %HH
  // escapes); WriteProperties percent-encodes them as needed.
  bool CheckProperties(const Properties& props) {
    return props.anchor.empty() || CheckAnchor(props.anchor);
  }

  // Appends `s`, percent-encoding bytes for which `allowed` is false.
  template <typename Allowed>
  void AppendEncoded(std::string_view s, Allowed allowed) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    for (char c : s) {
      if (allowed(c)) {
        tag_text_.push_back(c);
      } else {
        const auto b = static_cast<uint8_t>(c);
        tag_text_.push_back('%');
        tag_text_.push_back(kHex[b >> 4]);
        tag_text_.push_back(kHex[b & 15]);
      }
    }
  }

  // Writes the anchor and tag, if any. Returns true if anything was written.
  bool WriteProperties(const Properties& props) {
    if (props.anchor.empty() && props.tag.empty()) return false;  // common
    return WriteAnchorAndTag(props);
  }

  bool WriteAnchorAndTag(const Properties& props) {
    bool any = false;
    if (!props.anchor.empty()) {
      tag_text_.assign("&");
      tag_text_.append(props.anchor);
      Indicator(tag_text_);
      any = true;
    }
    if (!props.tag.empty()) {
      const std::string_view tag = props.tag;
      const auto tag_char = [](char c) {
        return detail::IsTagChar(c) && c != '%';
      };
      tag_text_.clear();
      if (tag == "!") {
        tag_text_.assign("!");
      } else if (tag.size() > kCoreTagPrefix.size() &&
                 tag.substr(0, kCoreTagPrefix.size()) == kCoreTagPrefix) {
        tag_text_.assign("!!");
        AppendEncoded(tag.substr(kCoreTagPrefix.size()), tag_char);
      } else if (tag.size() > 1 && tag[0] == '!') {
        tag_text_.assign("!");
        AppendEncoded(tag.substr(1), tag_char);
      } else {
        tag_text_.assign("!<");
        AppendEncoded(tag, [](char c) {
          return detail::Has(c, detail::kUriChar);
        });
        tag_text_.push_back('>');
      }
      Indicator(tag_text_);
      any = true;
    }
    return any;
  }

  // --- Scalars --------------------------------------------------------------

  enum class Format : uint8_t { kPlain, kFormatted, kLiteral, kError };

  bool Scalar(std::string_view value, Mode mode, const Properties& props) {
    if (!ok_ || !CheckProperties(props)) return false;
    // With a tag, the tag decides the type, not the style.
    if (mode == Mode::kString && !props.tag.empty()) mode = Mode::kTagged;
    const auto a = mode == Mode::kTrusted ? detail::StringAnalysis{}
                                          : detail::AnalyzeString(value);
    if (a.non_ascii) {
      if (detail::ValidateUtf8(value.data(), value.size()) != value.size()) {
        return Error(EmitError::kInvalidUtf8, "invalid UTF-8");
      }
      ascii_only_ = false;
    }
    Frame* f;
    if (!Prepare(&f)) return false;
    Slot slot;
    const bool key = IsKeyPosition(*f);
    if (key) {
      slot.key = true;
      slot.flow = f->kind == Kind::kFlowMapping;
    }
    // Keys are formatted before anything is written, so that a long key can
    // still get "?".
    Format format = Format::kPlain;
    if (key) {
      format = FormatScalar(value, mode, a, slot);
      if (format == Format::kError) return false;
      KeyPrefix(*f);
      const size_t size = format == Format::kPlain ? value.size()
                                                   : scratch_.size();
      // Implicit keys are limited to 1024 characters (with properties,
      // allowing for percent-encoding of the tag); longer keys use "?".
      if (size + props.anchor.size() + 3 * props.tag.size() + 4 >
          kMaxImplicitKey) {
        Indicator("?");
        f->explicit_key = true;
      }
    } else {
      if (!PlaceValue(*f, &slot)) return false;
    }
    WriteProperties(props);
    if (!key) {
      format = FormatScalar(value, mode, a, slot);
      if (format == Format::kError) return false;
    }
    switch (format) {
      case Format::kPlain: Text(value); break;
      case Format::kFormatted: Text(scratch_); break;
      case Format::kLiteral: WriteLiteral(value, slot); break;
      case Format::kError: break;
    }
    return NodeDone();
  }

  bool PlainAllowed(std::string_view value, Mode mode,
                    const detail::StringAnalysis& a, const Slot& slot) const {
    if (mode == Mode::kTrusted) return true;
    if (!(slot.flow ? a.plain_flow : a.plain_block)) return false;
    if (options_.escape_non_ascii && a.non_ascii) return false;
    if (mode == Mode::kString) {
      if (detail::MayResolveToNonString(value[0]) &&
          ResolvePlainScalar(value).kind != ScalarKind::kString) {
        return false;
      }
      if (options_.quote_yaml11 && detail::IsYaml11Ambiguous(value)) {
        return false;
      }
    }
    return true;
  }

  // Chooses the style of a scalar. Quoted scalars are formatted into
  // scratch_.
  Format FormatScalar(std::string_view value, Mode mode,
                      const detail::StringAnalysis& a, const Slot& slot) {
    if (PlainAllowed(value, mode, a, slot)) return Format::kPlain;
    if (mode == Mode::kRaw) {
      Error(EmitError::kInvalidArgument, "text cannot be a plain scalar");
      return Format::kError;
    }
    scratch_.clear();
    const bool escape_all = options_.escape_non_ascii && a.non_ascii;
    if (!a.newline && !a.escape && !escape_all) {
      scratch_.push_back('\'');
      for (size_t start = 0;;) {
        const size_t quote = value.find('\'', start);
        if (quote == std::string_view::npos) {
          scratch_.append(value.substr(start));
          break;
        }
        scratch_.append(value.substr(start, quote + 1 - start));
        scratch_.push_back('\'');
        start = quote + 1;
      }
      scratch_.push_back('\'');
      return Format::kFormatted;
    }
    if (a.newline && !a.escape && !escape_all && !slot.flow && !slot.key &&
        LiteralOk(value, slot)) {
      return Format::kLiteral;
    }
    AppendDoubleQuoted(value);
    return Format::kFormatted;
  }

  // A literal block needs an indentation indicator when its first non-empty
  // line starts with a space; at the document level that indicator is read
  // differently by different parsers, so use double quotes there.
  static bool NeedsIndentIndicator(std::string_view value) {
    size_t i = 0;
    while (i < value.size() && value[i] == '\n') ++i;
    return i < value.size() && value[i] == ' ';
  }

  bool LiteralOk(std::string_view value, const Slot& slot) const {
    return !(slot.root && NeedsIndentIndicator(value));
  }

  void WriteLiteral(std::string_view value, const Slot& slot) {
    size_t trailing = 0;
    while (trailing < value.size() &&
           value[value.size() - 1 - trailing] == '\n') {
      ++trailing;
    }
    const std::string_view body = value.substr(0, value.size() - trailing);
    std::string header = "|";
    if (NeedsIndentIndicator(body)) {
      header.push_back(static_cast<char>('0' + options_.indent));
    }
    if (body.empty() || trailing > 1) {
      header.push_back('+');
    } else if (trailing == 0) {
      header.push_back('-');
    }
    Text(header);
    const int indent = (slot.n < 0 ? 0 : slot.n) + options_.indent;
    size_t start = 0;
    while (start < body.size()) {
      size_t end = body.find('\n', start);
      if (end == std::string_view::npos) end = body.size();
      if (end > start) {
        Newline(indent);
        PutBytes(body.data() + start, end - start);
      } else {
        Put('\n');
      }
      start = end + 1;
    }
    line_has_content_ = true;
    pending_space_ = false;
    if (header.back() == '+') {
      // Keep the trailing line breaks: the line break after the header (if
      // there is no body) or after the last line, plus one per empty line.
      PutRepeated('\n', body.empty() ? trailing + 1 : trailing);
      line_has_content_ = false;
      column_ = 0;
    }
  }

  void AppendDoubleQuoted(std::string_view value) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    auto hex = [&](char prefix, uint32_t cp, int digits) {
      scratch_.push_back('\\');
      scratch_.push_back(prefix);
      for (int i = digits - 1; i >= 0; --i) {
        scratch_.push_back(kHex[(cp >> (i * 4)) & 15]);
      }
    };
    scratch_.push_back('"');
    for (size_t i = 0; i < value.size();) {
      const auto c = static_cast<uint8_t>(value[i]);
      if (c < 0x80) {
        ++i;
        switch (c) {
          case '"': scratch_.append("\\\""); continue;
          case '\\': scratch_.append("\\\\"); continue;
          case '\0': scratch_.append("\\0"); continue;
          case '\a': scratch_.append("\\a"); continue;
          case '\b': scratch_.append("\\b"); continue;
          case '\t': scratch_.append("\\t"); continue;
          case '\n': scratch_.append("\\n"); continue;
          case '\v': scratch_.append("\\v"); continue;
          case '\f': scratch_.append("\\f"); continue;
          case '\r': scratch_.append("\\r"); continue;
          case 0x1B: scratch_.append("\\e"); continue;
          default:
            if (c < 0x20 || c == 0x7F) {
              hex('x', c, 2);
            } else {
              scratch_.push_back(static_cast<char>(c));
            }
            continue;
        }
      }
      // Decode one UTF-8 sequence (validated earlier).
      const size_t len = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
      uint32_t cp = c & (len == 2 ? 0x1F : len == 3 ? 0x0F : 0x07);
      for (size_t k = 1; k < len; ++k) {
        cp = cp << 6 | (static_cast<uint8_t>(value[i + k]) & 0x3F);
      }
      if (cp == 0x85) {
        scratch_.append("\\N");
      } else if (cp == 0x2028) {
        scratch_.append("\\L");
      } else if (cp == 0x2029) {
        scratch_.append("\\P");
      } else if (cp < 0xA0) {
        hex('x', cp, 2);
      } else if (cp == 0xFEFF || cp == 0xFFFE || cp == 0xFFFF ||
                 options_.escape_non_ascii) {
        if (cp > 0xFFFF) {
          hex('U', cp, 8);
        } else {
          hex('u', cp, 4);
        }
      } else {
        scratch_.append(value.substr(i, len));
      }
      i += len;
    }
    scratch_.push_back('"');
  }

  Sink sink_;
  EmitOptions options_;
  EmitResult result_;
  bool ok_ = true;
  std::vector<Frame> stack_;
  std::unique_ptr<char[]> out_;  // output not yet written to the sink
  size_t out_len_ = 0;
  size_t out_cap_ = 0;
  std::string scratch_;     // the formatted scalar being written
  std::string number_;      // the formatted double being written
  std::string tag_text_;    // the formatted property being written
  std::string alias_text_;  // the formatted alias being written
  int column_ = 0;
  bool line_has_content_ = false;
  bool pending_space_ = false;  // a separating space is owed before content
  bool ascii_only_ = true;
  size_t documents_ = 0;
};

}  // namespace igname

#endif  // IGNAME_EMITTER_HPP_
