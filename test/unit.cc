// Unit tests for igname behavior not covered by the YAML test suite:
// encodings, error reporting, limits, the handler contract and the core
// schema.

// AIX and older versions of glibc define major() and minor() as macros in
// system headers. The library must compile with them. Include
// <sys/types.h> first so systems that declare them as functions instead
// (macOS) see the real declarations before the test macros exist.
#if defined(__has_include)
#if __has_include(<sys/types.h>)
#include <sys/types.h>
#endif
#endif
#ifndef major
#define major(dev) (dev)
#endif
#ifndef minor
#define minor(dev) (dev)
#endif

#include <igname/igname.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "event_printer.h"
#include "printable.h"

static int failures = 0;
static int checks = 0;

#define EXPECT(cond)                                                   \
  do {                                                                 \
    ++checks;                                                          \
    if (!(cond)) {                                                     \
      ++failures;                                                      \
      fprintf(stderr, "%s:%d: EXPECT(%s) failed\n", __FILE__, __LINE__, \
              #cond);                                                  \
    }                                                                  \
  } while (0)

#define EXPECT_EQ(a, b)                                                     \
  do {                                                                      \
    ++checks;                                                               \
    auto&& a_ = (a);                                                        \
    auto&& b_ = (b);                                                        \
    if (!(a_ == b_)) {                                                      \
      ++failures;                                                           \
      fprintf(stderr, "%s:%d: EXPECT_EQ(%s, %s) failed\n", __FILE__,        \
              __LINE__, #a, #b);                                            \
    }                                                                       \
  } while (0)

static std::string Events(std::string_view input, igname::Result* result) {
  EventPrinter printer;
  *result = igname::Parse(input, printer);
  return printer.out;
}

static std::string Events(std::string_view input) {
  igname::Result result;
  std::string out = Events(input, &result);
  if (!result) {
    fprintf(stderr, "unexpected error: %s at %u:%u\n", result.message,
            result.line, result.column);
    return "<error>";
  }
  return out;
}

static const char* kSimpleEvents =
    "+STR\n+DOC\n+MAP\n=VAL :a\n=VAL :b\n-MAP\n-DOC\n-STR\n";

static void TestEncodings() {
  // UTF-8 with BOM.
  EXPECT_EQ(Events("\xEF\xBB\xBF" "a: b"), kSimpleEvents);
  // UTF-16LE and UTF-16BE, with and without BOM.
  const std::string utf16le("\xFF\xFE" "a\0:\0 \0b\0", 10);
  const std::string utf16be("\xFE\xFF\0a\0:\0 \0b", 10);
  const std::string utf16le_nobom("a\0:\0 \0b\0", 8);
  const std::string utf16be_nobom("\0a\0:\0 \0b", 8);
  EXPECT_EQ(Events(utf16le), kSimpleEvents);
  EXPECT_EQ(Events(utf16be), kSimpleEvents);
  EXPECT_EQ(Events(utf16le_nobom), kSimpleEvents);
  EXPECT_EQ(Events(utf16be_nobom), kSimpleEvents);
  // UTF-16 surrogate pair (U+1F600).
  const std::string emoji16("\xFF\xFE" "\x3D\xD8\x00\xDE", 6);
  EXPECT_EQ(Events(emoji16),
            "+STR\n+DOC\n=VAL :\xF0\x9F\x98\x80\n-DOC\n-STR\n");
  // UTF-32LE and UTF-32BE.
  const std::string utf32le("\xFF\xFE\0\0a\0\0\0:\0\0\0 \0\0\0b\0\0\0", 20);
  const std::string utf32be("\0\0\xFE\xFF\0\0\0a\0\0\0:\0\0\0 \0\0\0b", 20);
  EXPECT_EQ(Events(utf32le), kSimpleEvents);
  EXPECT_EQ(Events(utf32be), kSimpleEvents);

  // Invalid encodings.
  igname::Result r;
  Events("a: \xC3\x28", &r);
  EXPECT(r.error == igname::Error::kInvalidEncoding);
  EXPECT_EQ(r.line, 1u);
  EXPECT_EQ(r.column, 4u);
  Events("a: \xED\xA0\x80", &r);  // encoded surrogate
  EXPECT(r.error == igname::Error::kInvalidEncoding);
  Events("a: \xC0\xAF", &r);  // overlong
  EXPECT(r.error == igname::Error::kInvalidEncoding);
  Events(std::string("\xFF\xFE" "\x00\xDC", 4), &r);  // lone low surrogate
  EXPECT(r.error == igname::Error::kInvalidEncoding);
  Events(std::string("\xFF\xFE" "a", 3), &r);  // truncated UTF-16
  EXPECT(r.error == igname::Error::kInvalidEncoding);

  // Control characters.
  Events(std::string("a: b\nc: \x01", 9), &r);
  EXPECT(r.error == igname::Error::kInvalidCharacter);
  EXPECT_EQ(r.line, 2u);
  EXPECT_EQ(r.column, 4u);
  Events(std::string("a: \0", 4), &r);
  EXPECT(r.error == igname::Error::kInvalidCharacter);
}

static void TestLineBreaks() {
  EXPECT_EQ(Events("a: b\r\n"), kSimpleEvents);
  EXPECT_EQ(Events("a: b\r"), kSimpleEvents);
  EXPECT_EQ(Events("a: |\r\n  x\r\n  y\r\n"),
            "+STR\n+DOC\n+MAP\n=VAL :a\n=VAL |x\\ny\\n\n-MAP\n-DOC\n-STR\n");
  // Error positions count CRLF as one line break.
  igname::Result r;
  Events("a: 1\r\nb: 2\r\n c: 3\r\n", &r);
  EXPECT(!r);
  EXPECT_EQ(r.line, 3u);
}

static void TestErrors() {
  igname::Result r;
  Events("a: 1\nb: [1, 2\n", &r);
  EXPECT(r.error == igname::Error::kSyntax);
  EXPECT(std::strlen(r.message) > 0);

  Events("key: \"value\n", &r);
  EXPECT(r.error == igname::Error::kSyntax);

  // Columns count code points, not bytes.
  Events("\xC3\xA9\xC3\xA9: [\n", &r);
  EXPECT(!r);
  EXPECT_EQ(r.line, 2u);
  Events("\xC3\xA9\xC3\xA9: @x\n", &r);
  EXPECT(!r);
  EXPECT_EQ(r.line, 1u);
  EXPECT_EQ(r.column, 5u);

  Events("a: b: c\n", &r);
  EXPECT(!r);
  EXPECT_EQ(r.column, 5u);

  Events("- !e!x a\n", &r);  // undefined tag handle
  EXPECT(!r);
  Events("%YAML 2.0\n--- a\n", &r);
  EXPECT(!r);
  Events("&a &b x\n", &r);
  EXPECT(!r);
  Events("*a &b\n", &r);
  EXPECT(!r);

  // Inputs of 2 GiB or more are rejected before they are read (the view
  // below is longer than its buffer, which is never read).
  const char small[8] = "a: 1\n";
  igname::BaseHandler h;
  for (size_t size : {size_t{1} << 31, size_t{1} << 32, size_t{1} << 40}) {
    r = igname::Parse(std::string_view(small, size), h);
    EXPECT(r.error == igname::Error::kInputTooLarge);
  }
}

struct AbortAfter : igname::BaseHandler {
  int remaining;
  int scalars = 0;
  explicit AbortAfter(int n) : remaining(n) {}
  bool OnScalar(std::string_view, igname::ScalarStyle,
                const igname::NodeInfo&) {
    ++scalars;
    return --remaining > 0;
  }
};

// DEL, C1 controls (but NEL), U+FFFE and U+FFFF are rejected outside quoted
// scalars, and otherwise parse as printable characters do.
static void TestNonPrintable() {
  const char* const kNonPrintable[] = {"\x7F", "\xC2\x80", "\xC2\x9F",
                                       "\xEF\xBF\xBE", "\xEF\xBF\xBF"};
  for (const char* c : kNonPrintable) {
    const std::string x(c);
    // Allowed in quoted scalars (also in their slow paths, and as keys).
    for (const std::string& ok :
         {"a: \"" + x + "\"\n", "a: '" + x + "'\n", "\"" + x + "\": 1\n",
          "a: \"x\\n" + x + "\"\n", "a: 'it''s " + x + "'\n",
          "a: \"x\n  " + x + " y\"\n", "[\"" + x + "\", '" + x + "']\n",
          "{'" + x + "': \"" + x + "\"}\n", "- \"" + x + x + "\"\n",
          "a: 1\r\nb: \"x\r\n  " + x + "\"\r\n"}) {
      igname::Result r;
      const std::string events = Events(ok, &r);
      EXPECT(r);
      EXPECT_EQ(MakePrintable(events),
                MakePrintable(Events(MakePrintable(ok))));
    }
    // Rejected everywhere else, at the character.
    for (const std::string& bad :
         {"a: 1 # " + x + "\n", "# " + x + "\na: 1\n", "a: b" + x + "\n",
          x + ": 1\n", "a: &x" + x + " 1\n", "%FOO " + x + "\n--- a\n",
          "a: |  # " + x + "\n  x\n", "a: |\n  " + x + "\n",
          "a: >\n  b " + x + "\n", "[1, # " + x + "\n 2]\n",
          "a: \"q\" # " + x + "\n", "a: 'q'\nb: c" + x + "\n"}) {
      igname::Result r;
      Events(bad, &r);
      EXPECT(r.error == igname::Error::kInvalidCharacter);
      Events(MakePrintable(bad), &r);
      EXPECT(r);
    }
  }
  // The position is the character's, in code points; one before a quoted
  // scalar is reported before the scalar is accepted.
  igname::Result r;
  Events("k: 1\n\xC3\xA9\xC3\xA9: 1 # \x7F\nv: '\x7F'\n", &r);
  EXPECT(r.error == igname::Error::kInvalidCharacter);
  EXPECT_EQ(r.line, 2u);
  EXPECT_EQ(r.column, 9u);
  // Also after line breaks are normalized.
  Events("k: 1\r\nv: 'a\r\n\r\n \x7F'\r\nw: b\x7F\r\n", &r);
  EXPECT(r.error == igname::Error::kInvalidCharacter);
  EXPECT_EQ(r.line, 5u);
  EXPECT_EQ(r.column, 5u);
  // NEL, U+00A0, U+FFFD and U+FEFF are printable.
  Events("a: b\xC2\x85" "c\xC2\xA0 # \xEF\xBF\xBD \xEF\xBB\xBF\n", &r);
  EXPECT(r);
  // UTF-16 and UTF-32 input is checked after transcoding.
  Events(std::string("\xFF\xFE" "a\0:\0 \0\x7F\0", 10), &r);
  EXPECT(r.error == igname::Error::kInvalidCharacter);
  Events(std::string("a\0\0\0:\0\0\0 \0\0\0\x80\0\0\0", 16), &r);
  EXPECT(r.error == igname::Error::kInvalidCharacter);
  Events(std::string("\xFF\xFE" "a\0:\0 \0'\0\xFE\xFF'\0", 14), &r);
  EXPECT(r);
}

static void TestAbort() {
  AbortAfter handler(2);
  igname::Result r = igname::Parse("[a, b, c, d]", handler);
  EXPECT(r.error == igname::Error::kAborted);
  EXPECT_EQ(handler.scalars, 2);
}

static void TestDepth() {
  igname::BaseHandler handler;
  igname::ParseOptions options;
  options.max_depth = 10;
  std::string flow(10, '[');
  flow += std::string(10, ']');
  EXPECT(igname::Parse(flow, handler, options));
  flow = std::string(11, '[') + std::string(11, ']');
  EXPECT(igname::Parse(flow, handler, options).error ==
         igname::Error::kDepthExceeded);

  std::string block;
  for (int i = 0; i < 11; ++i) block += std::string(i * 2, ' ') + "a:\n";
  EXPECT(igname::Parse(block, handler, options).error ==
         igname::Error::kDepthExceeded);

  // Deeply nested input fails cleanly with the default limit.
  std::string deep(1000000, '[');
  EXPECT(igname::Parse(deep, handler).error ==
         igname::Error::kDepthExceeded);
  std::string compact;
  for (int i = 0; i < 100000; ++i) compact += "- ";
  EXPECT(igname::Parse(compact, handler).error ==
         igname::Error::kDepthExceeded);
}

struct Capture : igname::BaseHandler {
  std::vector<std::string_view> views;
  std::vector<igname::Mark> marks;
  bool OnScalar(std::string_view value, igname::ScalarStyle,
                const igname::NodeInfo& info) {
    views.push_back(value);
    marks.push_back(info.mark);
    return true;
  }
  bool OnMappingStart(igname::CollectionStyle, const igname::NodeInfo& info) {
    marks.push_back(info.mark);
    return true;
  }
};

static void TestZeroCopyAndMarks() {
  const std::string input = "key: value\nq: 'single'\nd: \"double\"\n";
  Capture c;
  EXPECT(igname::Parse(input, c));
  EXPECT_EQ(c.views.size(), 6u);
  for (std::string_view v : c.views) {
    EXPECT(v.data() >= input.data() &&
           v.data() + v.size() <= input.data() + input.size());
  }
  // Mapping start, then each scalar.
  EXPECT_EQ(c.marks[0].line, 1u);
  EXPECT_EQ(c.marks[0].column, 1u);
  EXPECT_EQ(c.marks[2].line, 1u);  // "value"
  EXPECT_EQ(c.marks[2].column, 6u);
  EXPECT_EQ(c.marks[4].line, 2u);  // 'single'
  EXPECT_EQ(c.marks[4].column, 4u);

  Capture props;
  EXPECT(igname::Parse("- &a !t x\n", props));
  EXPECT_EQ(props.marks[0].column, 3u);  // marks start at the properties
}

static void ExpectPlain(std::string_view text, igname::ScalarKind kind) {
  igname::ScalarValue v = igname::ResolvePlainScalar(text);
  ++checks;
  if (v.kind != kind) {
    ++failures;
    fprintf(stderr, "ResolvePlainScalar(\"%.*s\"): kind %d, expected %d\n",
            static_cast<int>(text.size()), text.data(),
            static_cast<int>(v.kind), static_cast<int>(kind));
  }
}

static void TestCoreSchema() {
  using K = igname::ScalarKind;
  for (auto s : {"", "~", "null", "Null", "NULL"}) ExpectPlain(s, K::kNull);
  for (auto s : {"nULL", "nil", "None", "~~"}) ExpectPlain(s, K::kString);
  for (auto s : {"true", "True", "TRUE", "false", "False", "FALSE"}) {
    ExpectPlain(s, K::kBool);
  }
  for (auto s : {"yes", "no", "on", "off", "tRUE", "y"}) {
    ExpectPlain(s, K::kString);
  }
  for (auto s : {"0", "-0", "+12", "0o17", "0x1F", "0xff", "007"}) {
    ExpectPlain(s, K::kInt);
  }
  for (auto s : {"1.5", ".5", "1.", "1e3", "-1E-3", "+.inf", ".inf", "-.Inf",
                 ".INF", ".nan", ".NaN", ".NAN", "6.8523015e+5"}) {
    ExpectPlain(s, K::kFloat);
  }
  for (auto s : {"1_000", "0b1", "1.2.3", "+", "-", ".", "-.nan", "0o8",
                 "0x", "0o", "+0x1", "1e", "1e+", "e3", ".e3", "12:30",
                 "0x1G", "inf", "nan", "1,000"}) {
    ExpectPlain(s, K::kString);
  }

  auto v = igname::ResolvePlainScalar("0o17");
  EXPECT_EQ(v.integer, 15);
  v = igname::ResolvePlainScalar("0x1F");
  EXPECT_EQ(v.integer, 31);
  v = igname::ResolvePlainScalar("-9223372036854775808");
  EXPECT(v.kind == K::kInt && !v.overflow);
  EXPECT_EQ(v.integer, INT64_MIN);
  v = igname::ResolvePlainScalar("9223372036854775807");
  EXPECT(!v.overflow && v.integer == INT64_MAX);
  v = igname::ResolvePlainScalar("9223372036854775808");
  EXPECT(v.kind == K::kInt && v.overflow);
  EXPECT_EQ(v.number, 9223372036854775808.0);
  v = igname::ResolvePlainScalar("0xFFFFFFFFFFFFFFFFFF");
  EXPECT(v.kind == K::kInt && v.overflow);
  v = igname::ResolvePlainScalar("123456789012345678901234567890");
  EXPECT(v.overflow && v.number == 123456789012345678901234567890.0);
  v = igname::ResolvePlainScalar("0.1");
  EXPECT_EQ(v.number, 0.1);
  v = igname::ResolvePlainScalar("2.2250738585072011e-308");
  EXPECT_EQ(v.number, 2.2250738585072011e-308);
  v = igname::ResolvePlainScalar("1e400");
  EXPECT(v.kind == K::kFloat && std::isinf(v.number));
  v = igname::ResolvePlainScalar("-.inf");
  EXPECT(std::isinf(v.number) && v.number < 0);
  v = igname::ResolvePlainScalar(".nan");
  EXPECT(std::isnan(v.number));
  v = igname::ResolvePlainScalar("+1.5");
  EXPECT_EQ(v.number, 1.5);

  // Tags.
  using S = igname::ResolveStatus;
  using St = igname::ScalarStyle;
  igname::ScalarValue out;
  EXPECT(igname::ResolveScalar("12", St::kDoubleQuoted, "", &out) == S::kOk);
  EXPECT(out.kind == K::kString);
  EXPECT(igname::ResolveScalar("12", St::kPlain, "!", &out) == S::kOk);
  EXPECT(out.kind == K::kString);
  EXPECT(igname::ResolveScalar("12", St::kPlain, "tag:yaml.org,2002:str",
                               &out) == S::kOk);
  EXPECT(out.kind == K::kString);
  EXPECT(igname::ResolveScalar("12", St::kSingleQuoted,
                               "tag:yaml.org,2002:int", &out) == S::kOk);
  EXPECT(out.kind == K::kInt && out.integer == 12);
  EXPECT(igname::ResolveScalar("x", St::kPlain, "tag:yaml.org,2002:int",
                               &out) == S::kInvalid);
  EXPECT(igname::ResolveScalar("1", St::kPlain, "tag:yaml.org,2002:float",
                               &out) == S::kOk);
  EXPECT(out.kind == K::kFloat && out.number == 1.0);
  EXPECT(igname::ResolveScalar("yes", St::kPlain, "tag:yaml.org,2002:bool",
                               &out) == S::kInvalid);
  EXPECT(igname::ResolveScalar("", St::kPlain, "tag:yaml.org,2002:null",
                               &out) == S::kOk);
  EXPECT(out.kind == K::kNull);
  EXPECT(igname::ResolveScalar("x", St::kPlain, "tag:yaml.org,2002:binary",
                               &out) == S::kUnknownTag);
  EXPECT(igname::ResolveScalar("x", St::kPlain, "!custom", &out) ==
         S::kUnknownTag);
}

static void TestLinearTime() {
  // Parsing time must grow linearly with the input. Rather than comparing
  // against fixed limits (which would be flaky on slow, sanitized or
  // emulated builds), compare inputs of size n and 4n: a quadratic algorithm
  // would take about 16 times as long.
  igname::BaseHandler handler;
  auto time = [&](const std::string& input) {
    double best = 1e30;
    for (int i = 0; i < 3; ++i) {
      auto start = std::chrono::steady_clock::now();
      igname::Result r = igname::Parse(input, handler);
      EXPECT(r);
      best = std::min(best, std::chrono::duration<double>(
                                std::chrono::steady_clock::now() - start)
                                .count());
    }
    return best;
  };
  auto expect_linear = [&](const char* name, auto make) {
    const double t1 = time(make(1));
    const double t4 = time(make(4));
    ++checks;
    if (!(t4 < t1 * 8 + 0.01)) {
      ++failures;
      fprintf(stderr, "%s: 4x input took %.4fs vs %.4fs\n", name, t4, t1);
    }
  };
  expect_linear("long plain scalar", [](int k) {
    return std::string(static_cast<size_t>(k) << 20, 'x');
  });
  expect_linear("long flow sequence", [](int k) {
    std::string s = "[";
    for (int i = 0; i < k * 100000; ++i) s += "a, ";
    return s + "]";
  });
  expect_linear("multi-line plain scalar", [](int k) {
    std::string s;
    for (int i = 0; i < k * 100000; ++i) s += "word\n";
    return s;
  });
  expect_linear("block mapping", [](int k) {
    std::string s;
    for (int i = 0; i < k * 50000; ++i) {
      s += "k" + std::to_string(i) + ": " + std::string(100, 'v') + "\n";
    }
    return s;
  });
  expect_linear("compact nested sequences", [](int k) {
    std::string s;
    for (int i = 0; i < k * 20000; ++i) s += "- - - - a: [b, {c: d}]\n";
    return s;
  });
}

// Regressions found by fuzzing (cases the YAML test suite does not cover).
static void TestRegressions() {
  // A quote inside a plain scalar that starts with ':' does not start a
  // quoted scalar when looking ahead for an implicit key.
  EXPECT_EQ(Events("{:',[c',{[]}]: }"),
            "+STR\n+DOC\n+MAP {}\n=VAL ::'\n=VAL :\n+SEQ []\n=VAL :c'\n"
            "+MAP {}\n+SEQ []\n-SEQ\n=VAL :\n-MAP\n-SEQ\n=VAL :\n-MAP\n"
            "-DOC\n-STR\n");
  EXPECT_EQ(Events("{-':',[c',{[]}]: }"),
            "+STR\n+DOC\n+MAP {}\n=VAL :-':'\n=VAL :\n+SEQ []\n=VAL :c'\n"
            "+MAP {}\n+SEQ []\n-SEQ\n=VAL :\n-MAP\n-SEQ\n=VAL :\n-MAP\n"
            "-DOC\n-STR\n");
  EXPECT_EQ(Events("[a 'b, c']: x"),
            "+STR\n+DOC\n+MAP\n+SEQ []\n=VAL :a 'b\n=VAL :c'\n-SEQ\n"
            "=VAL :x\n-MAP\n-DOC\n-STR\n");
  EXPECT_EQ(Events("[? 'a]', &x 'b]', !t 'c]']: x"),
            "+STR\n+DOC\n+MAP\n+SEQ []\n+MAP {}\n=VAL 'a]\n=VAL :\n-MAP\n"
            "=VAL &x 'b]\n=VAL <!t> 'c]\n-SEQ\n=VAL :x\n-MAP\n-DOC\n"
            "-STR\n");
  // Verbatim tags may contain flow indicators.
  EXPECT_EQ(Events("[{!<tag:[x> a: b}]"),
            "+STR\n+DOC\n+SEQ []\n+MAP {}\n=VAL <tag:[x> :a\n=VAL :b\n"
            "-MAP\n-SEQ\n-DOC\n-STR\n");
  EXPECT_EQ(Events("[!<tag:]x> a, b]: c"),
            "+STR\n+DOC\n+MAP\n+SEQ []\n=VAL <tag:]x> :a\n=VAL :b\n-SEQ\n"
            "=VAL :c\n-MAP\n-DOC\n-STR\n");
  // ...but it does after a JSON-like key.
  EXPECT_EQ(Events("{\"a\":'b, c'}: x"),
            "+STR\n+DOC\n+MAP\n+MAP {}\n=VAL \"a\n=VAL 'b, c\n-MAP\n"
            "=VAL :x\n-MAP\n-DOC\n-STR\n");
}

int main() {
  TestEncodings();
  TestLineBreaks();
  TestErrors();
  TestNonPrintable();
  TestAbort();
  TestDepth();
  TestZeroCopyAndMarks();
  TestCoreSchema();
  TestLinearTime();
  TestRegressions();
  printf("%d checks, %d failures\n", checks, failures);
  return failures == 0 ? 0 : 1;
}
