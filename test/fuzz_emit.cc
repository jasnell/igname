// libFuzzer harness for the emitter API. The input drives a sequence of
// emitter calls (including misuse). If Finish() succeeds, the output must
// parse, read back as exactly the events the calls described, and reformat
// to itself.
//
//   clang++ -std=c++20 -g -O1 -fsanitize=fuzzer,address,undefined \
//     -fno-exceptions -fno-rtti -Iinclude test/fuzz_emit.cc -o fuzz_emit

#include <igname/emitter.hpp>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "canonical.h"

namespace {

#define CHECK(x)       \
  do {                 \
    if (!(x)) abort(); \
  } while (0)

class Input {
 public:
  Input(const uint8_t* data, size_t size) : data_(data), size_(size) {}
  bool empty() const { return pos_ >= size_; }
  uint8_t Byte() { return pos_ < size_ ? data_[pos_++] : 0; }
  uint64_t Word() {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v = v << 8 | Byte();
    return v;
  }

 private:
  const uint8_t* data_;
  size_t size_;
  size_t pos_ = 0;
};

// Pieces that strings are built from: indicators, whitespace, line breaks,
// escapes, words that resolve to other types, and multi-byte characters.
constexpr const char* kPieces[] = {
    "a",  "b",   " ",    "  ",   ":",   "#",    "-",    "?",   "'",
    "\"", "\\",  "\n",   "\t",   ",",   "[",    "]",    "{",   "}",
    "&",  "*",   "!",    "|",    ">",   "%",    "@",    "`",   "~",
    "0",  "1",   ".",    "e",    "x",   "+",    "_",    "yes", "null",
    "true", "---", "...", "\x01", "\x7F", "\r", "\xC3\xA9",
    "\xE2\x80\xA8", "\xEF\xBB\xBF", "\xC2\x85", "\xF0\x9F\x98\x80",
    "\xC3",  // invalid UTF-8 on its own
};
constexpr const char* kAnchors[] = {"a", "b1", "x-y", "\xC3\xA9"};
constexpr const char* kTags[] = {
    "", "", "", "!", "!local", "tag:yaml.org,2002:str",
    "tag:yaml.org,2002:map", "tag:example.com,2000:app/x"};

using Emitter = igname::Emitter<igname::StringSink>;

void AppendValue(std::string* out, std::string_view value) {
  for (char c : value) {
    if (c == '\n') {
      *out += "\\n";
    } else if (c == '\\') {
      *out += "\\\\";
    } else {
      *out += c;
    }
  }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  Input in(data, size);
  igname::EmitOptions options;
  const uint8_t flags = in.Byte();
  options.indent = 1 + flags % 4;
  options.indent_sequences = flags & 0x10;
  options.escape_non_ascii = flags & 0x20;
  options.quote_yaml11 = flags & 0x40;
  options.explicit_document_start = flags & 0x80;
  options.max_depth = 64;

  std::string out;
  Emitter e(&out, options);
  std::string unused;
  const Emitter other(&unused);  // default options, for PrepareKey()
  // The expected canonical events, and the open collections (true: mapping).
  std::string expected;
  std::vector<bool> stack;
  bool ok = true;

  auto props_text = [](const igname::Properties& p) {
    std::string s;
    if (!p.anchor.empty()) {
      s += " &";
      s += p.anchor;
    }
    if (!p.tag.empty()) {
      s += " <";
      s += p.tag;
      s += '>';
    }
    return s;
  };
  auto node_start = [&] {
    if (stack.empty()) expected += "+DOC\n";
  };
  auto node_end = [&] {
    if (stack.empty()) expected += "-DOC\n";
  };

  while (ok && !in.empty()) {
    const uint8_t op = in.Byte();
    igname::Properties props;
    if (op & 0x80) {
      const uint8_t p = in.Byte();
      if (p & 1) props.anchor = kAnchors[(p >> 1) % std::size(kAnchors)];
      props.tag = kTags[(p >> 3) % std::size(kTags)];
    }
    const auto style = (op & 0x40) ? igname::CollectionStyle::kFlow
                                   : igname::CollectionStyle::kBlock;
    switch (op & 0x0F) {
      case 0:
      case 1: {
        const bool mapping = op & 1;
        const std::string ev = (mapping ? "+MAP" : "+SEQ") + props_text(props);
        const size_t mark = expected.size();
        node_start();
        ok = mapping ? e.BeginMapping(style, props)
                     : e.BeginSequence(style, props);
        if (ok) {
          expected += ev + "\n";
          stack.push_back(mapping);
        } else {
          expected.resize(mark);
        }
        break;
      }
      case 2: {
        const bool mapping = !stack.empty() && stack.back();
        // Sometimes end the wrong kind on purpose.
        const bool wrong = (op & 0x30) == 0x30;
        ok = (mapping != wrong) ? e.EndMapping() : e.EndSequence();
        if (ok) {
          expected += mapping ? "-MAP\n" : "-SEQ\n";
          stack.pop_back();
          node_end();
        }
        break;
      }
      case 3:
      case 4:
      case 5:
      case 6: {
        std::string s;
        for (int n = in.Byte() % 12; n > 0; --n) {
          s += kPieces[in.Byte() % std::size(kPieces)];
        }
        node_start();
        if ((op & 0x30) && props.anchor.empty() && props.tag.empty()) {
          // A prepared key writes what String() writes, anywhere; one
          // prepared with other options falls back to String().
          ok = e.Key((op & 0x30) == 0x30 ? other.PrepareKey(s)
                                         : e.PrepareKey(s));
        } else {
          ok = e.String(s, props);
        }
        if (ok) {
          expected += "=VAL" + props_text(props) + " '";
          AppendValue(&expected, s);
          expected += '\n';
          node_end();
        }
        break;
      }
      case 7:
      case 8: {
        std::string text;
        node_start();
        if (op & 0x10) {
          const auto v = static_cast<int64_t>(in.Word());
          text = std::to_string(v);
          ok = e.Int(v, props);
        } else {
          double v;
          const uint64_t bits = in.Word();
          memcpy(&v, &bits, sizeof(v));
          igname::detail::FormatDouble(v, &text);
          ok = e.Double(v, props);
        }
        if (ok) {
          // Tagged scalars are always "quoted" in the canonical form.
          expected += "=VAL" + props_text(props) +
                      (props.tag.empty() ? " :" : " '") + text + "\n";
          node_end();
        }
        break;
      }
      case 9: {
        const int which = in.Byte() % 3;
        node_start();
        ok = which == 0   ? e.Null(props)
             : which == 1 ? e.Bool(true, props)
                          : e.Bool(false, props);
        if (ok) {
          expected += "=VAL" + props_text(props) +
                      (props.tag.empty() ? " :" : " '") +
                      (which == 0 ? "null" : which == 1 ? "true" : "false") +
                      "\n";
          node_end();
        }
        break;
      }
      case 10: {
        const char* anchor = kAnchors[in.Byte() % std::size(kAnchors)];
        node_start();
        ok = e.Alias(anchor);
        if (ok) {
          expected += std::string("=ALI *") + anchor + "\n";
          node_end();
        }
        break;
      }
      case 11: {
        std::string s;
        for (int n = in.Byte() % 8; n > 0; --n) {
          s += kPieces[in.Byte() % std::size(kPieces)];
        }
        node_start();
        ok = e.RawScalar(s, props);
        if (ok) {
          // The text was written plain: it reads back as itself, with the
          // type the core schema gives it.
          const bool str = !props.tag.empty() ||
                           igname::ResolvePlainScalar(s).kind ==
                               igname::ScalarKind::kString;
          expected += "=VAL" + props_text(props) + (str ? " '" : " :");
          AppendValue(&expected, s.empty() && !str ? "null" : s);
          expected += '\n';
          node_end();
        }
        break;
      }
      default: {
        // A long key, to exercise the explicit key form.
        std::string s(1000 + in.Byte() * 4, 'k');
        node_start();
        ok = e.String(s, props);
        if (ok) {
          expected += "=VAL" + props_text(props) + " '" + s + "\n";
          node_end();
        }
        break;
      }
    }
  }
  if (!ok) {
    // After an error, everything fails.
    CHECK(!e.result());
    CHECK(!e.Int(1));
    CHECK(!e.Finish());
    return 0;
  }
  if (!e.Finish()) {
    CHECK(!stack.empty() || !e.result());
    return 0;
  }
  CHECK(stack.empty());

  Canonical canonical;
  igname::Result r = igname::Parse(out, canonical);
  if (!r || canonical.out != expected) {
    fprintf(stderr, "--- output:\n%s--- expected:\n%s--- actual:\n%s",
            out.c_str(), expected.c_str(), canonical.out.c_str());
    abort();
  }

  std::string again;
  Emitter e2(&again, options);
  CHECK(igname::Parse(out, e2) && e2.Finish());
  if (again != out) {
    fprintf(stderr, "--- output:\n%s--- reformatted:\n%s", out.c_str(),
            again.c_str());
    abort();
  }
  return 0;
}
