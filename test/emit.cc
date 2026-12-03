// Emitter tests.
//
//   emit [<suite-dir>]
//
// Unit tests of the emitter API and style choices, and (given the YAML test
// suite) a round trip of every valid suite case: parse -> emit -> parse must
// give the same canonical event stream, and emitting the output again must
// reproduce it byte for byte. The round trip runs with several option sets.

#include <igname/emitter.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "canonical.h"

namespace fs = std::filesystem;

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

#define EXPECT_STR(actual, expected)                                       \
  do {                                                                     \
    ++checks;                                                              \
    const std::string a_ = (actual);                                       \
    const std::string e_ = (expected);                                     \
    if (a_ != e_) {                                                        \
      ++failures;                                                          \
      fprintf(stderr, "%s:%d: %s\n--- expected:\n%s--- actual:\n%s---\n", \
              __FILE__, __LINE__, #actual, e_.c_str(), a_.c_str());        \
    }                                                                      \
  } while (0)

using Emitter = igname::Emitter<igname::StringSink>;

// Reformats `input`. Returns false on a parse or emit error.
static bool Reformat(std::string_view input, const igname::EmitOptions& opts,
                     std::string* out, std::string* error) {
  out->clear();
  Emitter e(out, opts);
  igname::Result r = igname::Parse(input, e);
  if (!r) {
    *error = e.result() ? r.message : e.result().message;
    return false;
  }
  if (!e.Finish()) {
    *error = e.result().message;
    return false;
  }
  return true;
}

static bool CanonicalEvents(std::string_view input, std::string* out) {
  Canonical c;
  igname::Result r = igname::Parse(input, c);
  *out = std::move(c.out);
  return static_cast<bool>(r);
}

// --- Unit tests -------------------------------------------------------------

template <typename F>
static std::string Emit(F f, const igname::EmitOptions& opts = {}) {
  std::string out;
  Emitter e(&out, opts);
  f(e);
  if (!e.Finish()) return std::string("<error: ") + e.result().message + ">";
  return out;
}

static std::string EmitString(std::string_view s,
                              const igname::EmitOptions& opts = {}) {
  return Emit([&](Emitter& e) { e.String(s); }, opts);
}

// The string as a mapping value, in block and in flow context.
static std::string EmitValue(std::string_view s) {
  return Emit([&](Emitter& e) {
    e.BeginMapping();
    e.String("k");
    e.String(s);
    e.EndMapping();
  });
}

// Emits a string, parses it back and checks the value and that it resolves
// as a string under the core schema.
static void ExpectStringRoundTrip(std::string_view s,
                                  const igname::EmitOptions& opts = {}) {
  for (int context = 0; context < 3; ++context) {
    std::string out = Emit(
        [&](Emitter& e) {
          if (context == 0) {
            e.String(s);
            return;
          }
          e.BeginMapping(context == 2 ? igname::CollectionStyle::kFlow
                                      : igname::CollectionStyle::kBlock);
          e.String(s);
          e.String(s);
          e.EndMapping();
        },
        opts);
    struct Check : igname::BaseHandler {
      std::string_view expected;
      int scalars = 0;
      bool ok = true;
      bool OnScalar(std::string_view v, igname::ScalarStyle style,
                    const igname::NodeInfo& info) {
        ++scalars;
        igname::ScalarValue value;
        if (v != expected ||
            igname::ResolveScalar(v, style, info.tag, &value) !=
                igname::ResolveStatus::kOk ||
            value.kind != igname::ScalarKind::kString) {
          ok = false;
        }
        return true;
      }
    } check;
    check.expected = s;
    igname::Result r = igname::Parse(out, check);
    ++checks;
    if (!r || !check.ok || check.scalars != (context == 0 ? 1 : 2)) {
      ++failures;
      fprintf(stderr, "string round trip failed (context %d) for:\n%s\n", context,
              out.c_str());
    }
  }
}

static void TestScalarStyles() {
  EXPECT_STR(EmitString("hello world"), "hello world\n");
  EXPECT_STR(EmitString(""), "''\n");
  EXPECT_STR(EmitString("true"), "'true'\n");
  EXPECT_STR(EmitString("null"), "'null'\n");
  EXPECT_STR(EmitString("~"), "'~'\n");
  EXPECT_STR(EmitString("12"), "'12'\n");
  EXPECT_STR(EmitString("0x1F"), "'0x1F'\n");
  EXPECT_STR(EmitString("1.5e3"), "'1.5e3'\n");
  EXPECT_STR(EmitString(".inf"), "'.inf'\n");
  // YAML 1.1 types are quoted by default.
  EXPECT_STR(EmitString("yes"), "'yes'\n");
  EXPECT_STR(EmitString("off"), "'off'\n");
  EXPECT_STR(EmitString("0755"), "'0755'\n");
  EXPECT_STR(EmitString("1:20"), "'1:20'\n");
  EXPECT_STR(EmitString("2001-12-14"), "'2001-12-14'\n");
  EXPECT_STR(EmitString("1_000"), "'1_000'\n");
  igname::EmitOptions no11;
  no11.quote_yaml11 = false;
  EXPECT_STR(EmitString("yes", no11), "yes\n");
  EXPECT_STR(EmitString("0755", no11), "'0755'\n");  // an int in YAML 1.2
  EXPECT_STR(EmitString("v1.2.3"), "v1.2.3\n");
  EXPECT_STR(EmitString("<<"), "'<<'\n");
  // Indicators.
  EXPECT_STR(EmitString("- a"), "'- a'\n");
  EXPECT_STR(EmitString("-a"), "-a\n");
  EXPECT_STR(EmitString("-"), "'-'\n");
  EXPECT_STR(EmitString(":a"), ":a\n");
  EXPECT_STR(EmitString("a: b"), "'a: b'\n");
  EXPECT_STR(EmitString("a:b"), "a:b\n");
  EXPECT_STR(EmitString("a:"), "'a:'\n");
  EXPECT_STR(EmitString("a #b"), "'a #b'\n");
  EXPECT_STR(EmitString("a#b"), "a#b\n");
  EXPECT_STR(EmitString("#a"), "'#a'\n");
  EXPECT_STR(EmitString("&a"), "'&a'\n");
  EXPECT_STR(EmitString("*a"), "'*a'\n");
  EXPECT_STR(EmitString("!a"), "'!a'\n");
  EXPECT_STR(EmitString("%a"), "'%a'\n");
  EXPECT_STR(EmitString("@a"), "'@a'\n");
  EXPECT_STR(EmitString("`a"), "'`a'\n");
  EXPECT_STR(EmitString("[a]"), "'[a]'\n");
  EXPECT_STR(EmitString("a[b]"), "a[b]\n");
  EXPECT_STR(EmitString("---"), "'---'\n");
  EXPECT_STR(EmitString("...x"), "'...x'\n");
  EXPECT_STR(EmitString(" a"), "' a'\n");
  EXPECT_STR(EmitString("a "), "'a '\n");
  EXPECT_STR(EmitString("it's"), "it's\n");
  EXPECT_STR(EmitString("'a'"), "'''a'''\n");
  EXPECT_STR(EmitString("\"a\""), "'\"a\"'\n");
  EXPECT_STR(EmitString("a\tb"), "a\tb\n");
  // Flow context quotes flow indicators.
  EXPECT_STR(Emit([](Emitter& e) {
               e.BeginSequence(igname::CollectionStyle::kFlow);
               e.String("a,b");
               e.String("a[b");
               e.String("a:b");
               e.String("-[");
               e.EndSequence();
             }),
             "['a,b', 'a[b', a:b, '-[']\n");
  // Escapes.
  EXPECT_STR(EmitString(std::string_view("a\0b", 3)), "\"a\\0b\"\n");
  EXPECT_STR(EmitString("a\x01" "b"), "\"a\\x01b\"\n");
  EXPECT_STR(EmitString("\x1B[0m"), "\"\\e[0m\"\n");
  EXPECT_STR(EmitString("a\rb"), "\"a\\rb\"\n");
  EXPECT_STR(EmitString("a\x7F"), "\"a\\x7F\"\n");
  EXPECT_STR(EmitString("\xC2\x85"), "\"\\N\"\n");
  EXPECT_STR(EmitString("\xE2\x80\xA8"), "\"\\L\"\n");
  EXPECT_STR(EmitString("\xEF\xBB\xBF" "a"), "\"\\uFEFFa\"\n");
  EXPECT_STR(EmitString("a\\b\"c\n\x01"), "\"a\\\\b\\\"c\\n\\x01\"\n");
  // Non-ASCII is written as is, or escaped.
  EXPECT_STR(EmitString("caf\xC3\xA9"), "caf\xC3\xA9\n");
  igname::EmitOptions ascii;
  ascii.escape_non_ascii = true;
  EXPECT_STR(EmitString("caf\xC3\xA9", ascii), "\"caf\\u00E9\"\n");
  EXPECT_STR(EmitString("\xF0\x9F\x98\x80", ascii), "\"\\U0001F600\"\n");
  EXPECT_STR(EmitString("cafe", ascii), "cafe\n");
}

static void TestLiterals() {
  EXPECT_STR(EmitValue("a\nb\n"), "k: |\n  a\n  b\n");
  EXPECT_STR(EmitValue("a\nb"), "k: |-\n  a\n  b\n");
  EXPECT_STR(EmitValue("a\nb\n\n"), "k: |+\n  a\n  b\n\n");
  EXPECT_STR(EmitValue("a\n\nb\n"), "k: |\n  a\n\n  b\n");
  EXPECT_STR(EmitValue("\n"), "k: |+\n\n");
  EXPECT_STR(EmitValue("\n\n"), "k: |+\n\n\n");
  EXPECT_STR(EmitValue(" a\nb\n"), "k: |2\n   a\n  b\n");
  EXPECT_STR(EmitValue("\n a\n"), "k: |2\n\n   a\n");
  EXPECT_STR(EmitValue("a\n\x01"), "k: \"a\\n\\x01\"\n");
  // Literal at the root, and the root case that needs an indicator.
  EXPECT_STR(EmitString("a\nb\n"), "|\n  a\n  b\n");
  EXPECT_STR(EmitString(" a\nb\n"), "\" a\\nb\\n\"\n");
  // Keys and flow values use double quotes.
  EXPECT_STR(Emit([](Emitter& e) {
               e.BeginMapping();
               e.String("a\nb");
               e.Int(1);
               e.EndMapping();
             }),
             "\"a\\nb\": 1\n");
  EXPECT_STR(Emit([](Emitter& e) {
               e.BeginSequence(igname::CollectionStyle::kFlow);
               e.String("a\nb");
               e.EndSequence();
             }),
             "[\"a\\nb\"]\n");
  // Sequence entries and nested values.
  EXPECT_STR(Emit([](Emitter& e) {
               e.BeginSequence();
               e.String("a\nb\n");
               e.BeginMapping();
               e.String("k");
               e.String("c\nd\n");
               e.EndMapping();
               e.EndSequence();
             }),
             "- |\n  a\n  b\n- k: |\n    c\n    d\n");
  // A keep literal followed by more content.
  EXPECT_STR(Emit([](Emitter& e) {
               e.BeginMapping();
               e.String("a");
               e.String("x\n\n");
               e.String("b");
               e.Int(1);
               e.EndMapping();
             }),
             "a: |+\n  x\n\nb: 1\n");
}

static void TestNumbers() {
  EXPECT_STR(Emit([](Emitter& e) { e.Int(0); }), "0\n");
  EXPECT_STR(Emit([](Emitter& e) { e.Int(INT64_MIN); }),
             "-9223372036854775808\n");
  EXPECT_STR(Emit([](Emitter& e) { e.Double(1.5); }), "1.5\n");
  EXPECT_STR(Emit([](Emitter& e) { e.Double(1.0); }), "1.0\n");
  EXPECT_STR(Emit([](Emitter& e) { e.Double(-0.0); }), "-0.0\n");
  EXPECT_STR(Emit([](Emitter& e) { e.Double(0.1); }), "0.1\n");
  EXPECT_STR(Emit([](Emitter& e) { e.Double(1e300); }), "1e+300\n");
  EXPECT_STR(Emit([](Emitter& e) { e.Double(INFINITY); }), ".inf\n");
  EXPECT_STR(Emit([](Emitter& e) { e.Double(-INFINITY); }), "-.inf\n");
  EXPECT_STR(Emit([](Emitter& e) { e.Double(NAN); }), ".nan\n");
  EXPECT_STR(Emit([](Emitter& e) { e.Null(); }), "null\n");
  EXPECT_STR(Emit([](Emitter& e) { e.Bool(true); }), "true\n");
  EXPECT_STR(Emit([](Emitter& e) { e.RawScalar("123456789012345678901234"); }),
             "123456789012345678901234\n");
  // Doubles read back exactly.
  const double values[] = {0.1, 1.0 / 3, 5e-324, 1.7976931348623157e308,
                           123456789.125, -2.5e-10, 1e21, 1e15};
  for (double v : values) {
    std::string out = Emit([&](Emitter& e) { e.Double(v); });
    out.pop_back();
    igname::ScalarValue sv;
    EXPECT(igname::ResolvePlainScalar(out).kind == igname::ScalarKind::kFloat);
    sv = igname::ResolvePlainScalar(out);
    EXPECT(sv.number == v);
  }
}

static void TestCollections() {
  EXPECT_STR(Emit([](Emitter& e) {
               e.BeginMapping();
               e.String("name");
               e.String("app");
               e.String("ports");
               e.BeginSequence();
               e.Int(80);
               e.Int(443);
               e.EndSequence();
               e.String("env");
               e.BeginMapping();
               e.String("A");
               e.String("1");
               e.EndMapping();
               e.EndMapping();
             }),
             "name: app\nports:\n  - 80\n  - 443\nenv:\n  A: '1'\n");
  igname::EmitOptions flat;
  flat.indent_sequences = false;
  flat.indent = 4;
  EXPECT_STR(Emit(
                 [](Emitter& e) {
                   e.BeginMapping();
                   e.String("a");
                   e.BeginSequence();
                   e.BeginMapping();
                   e.String("b");
                   e.Int(1);
                   e.String("c");
                   e.Int(2);
                   e.EndMapping();
                   e.EndSequence();
                   e.String("d");
                   e.BeginMapping();
                   e.String("e");
                   e.Int(3);
                   e.EndMapping();
                   e.EndMapping();
                 },
                 flat),
             "a:\n- b: 1\n  c: 2\nd:\n    e: 3\n");
  // Nested sequences are compact.
  EXPECT_STR(Emit([](Emitter& e) {
               e.BeginSequence();
               e.BeginSequence();
               e.Int(1);
               e.Int(2);
               e.EndSequence();
               e.BeginMapping();
               e.String("a");
               e.Int(1);
               e.String("b");
               e.Int(2);
               e.EndMapping();
               e.EndSequence();
             }),
             "- - 1\n  - 2\n- a: 1\n  b: 2\n");
  // Empty collections.
  EXPECT_STR(Emit([](Emitter& e) {
               e.BeginMapping();
               e.String("a");
               e.BeginSequence();
               e.EndSequence();
               e.String("b");
               e.BeginMapping();
               e.EndMapping();
               e.EndMapping();
             }),
             "a: []\nb: {}\n");
  EXPECT_STR(Emit([](Emitter& e) {
               e.BeginSequence();
               e.EndSequence();
             }),
             "[]\n");
  // Flow collections.
  EXPECT_STR(Emit([](Emitter& e) {
               e.BeginMapping();
               e.String("a");
               e.BeginSequence(igname::CollectionStyle::kFlow);
               e.Int(1);
               e.BeginMapping();  // nested in flow: flow
               e.String("x");
               e.Null();
               e.EndMapping();
               e.EndSequence();
               e.EndMapping();
             }),
             "a: [1, {x: null}]\n");
  // Collection keys use "?".
  EXPECT_STR(Emit([](Emitter& e) {
               e.BeginMapping();
               e.BeginSequence();
               e.Int(1);
               e.Int(2);
               e.EndSequence();
               e.String("v");
               e.EndMapping();
             }),
             "? - 1\n  - 2\n: v\n");
  EXPECT_STR(Emit([](Emitter& e) {
               e.BeginMapping();
               e.BeginMapping(igname::CollectionStyle::kFlow);
               e.String("a");
               e.Int(1);
               e.EndMapping();
               e.BeginSequence();
               e.Int(1);
               e.EndSequence();
               e.EndMapping();
             }),
             "? {a: 1}\n: - 1\n");
  // Long keys use "?".
  const std::string long_key(1100, 'k');
  EXPECT_STR(Emit([&](Emitter& e) {
               e.BeginMapping();
               e.String(long_key);
               e.Int(1);
               e.EndMapping();
             }),
             "? " + long_key + "\n: 1\n");
}

static void TestProperties() {
  EXPECT_STR(Emit([](Emitter& e) {
               e.BeginMapping();
               e.String("a");
               e.String("x", {"anc", ""});
               e.String("b");
               e.Alias("anc");
               e.Alias("anc");  // alias as a key
               e.Int(1);
               e.EndMapping();
             }),
             "a: &anc x\nb: *anc\n*anc : 1\n");
  EXPECT_STR(Emit([](Emitter& e) {
               e.BeginMapping({}, {"m", "tag:yaml.org,2002:map"});
               e.String("a");
               e.BeginSequence({}, {"", "!local"});
               e.String("x", {"", "tag:yaml.org,2002:str"});
               e.String("y", {"", "tag:example.com,2000:t"});
               e.String("z", {"", "!"});
               e.EndSequence();
               e.EndMapping();
             }),
             "&m !!map\na: !local\n  - !!str x\n  - !<tag:example.com,2000:t> "
             "y\n  - ! z\n");
  // Tags with characters that need percent-encoding.
  EXPECT_STR(Emit([](Emitter& e) { e.String("x", {"", "!a,b"}); }),
             "!a%2Cb x\n");
  // A tagged plain scalar from the parser stays plain.
  std::string out, err;
  EXPECT(Reformat("!!int 12\n", {}, &out, &err));
  EXPECT_STR(out, "!!int 12\n");
}

static void TestDocuments() {
  EXPECT_STR(Emit([](Emitter& e) {
               e.Int(1);
               e.Int(2);
             }),
             "1\n--- 2\n");
  EXPECT_STR(Emit([](Emitter& e) {
               e.BeginMapping();
               e.String("a");
               e.Int(1);
               e.EndMapping();
               e.BeginMapping();
               e.String("b");
               e.Int(2);
               e.EndMapping();
             }),
             "a: 1\n---\nb: 2\n");
  igname::EmitOptions explicit_docs;
  explicit_docs.explicit_document_start = true;
  explicit_docs.explicit_document_end = true;
  EXPECT_STR(Emit(
                 [](Emitter& e) {
                   e.BeginSequence();
                   e.Int(1);
                   e.EndSequence();
                   e.String("x");
                 },
                 explicit_docs),
             "---\n- 1\n...\n--- x\n...\n");
  // An empty stream.
  EXPECT_STR(Emit([](Emitter&) {}), "");
  // ascii_only().
  std::string s;
  {
    Emitter e(&s);
    e.String("abc");
    EXPECT(e.ascii_only());
    e.String("\xC3\xA9");
    EXPECT(!e.ascii_only());
  }
}

static void TestErrors() {
  auto error = [](auto f) {
    std::string out;
    Emitter e(&out);
    f(e);
    e.Finish();
    return e.result().error;
  };
  using igname::EmitError;
  EXPECT(error([](Emitter& e) { e.EndMapping(); }) ==
         EmitError::kInvalidState);
  EXPECT(error([](Emitter& e) { e.BeginMapping(); }) ==
         EmitError::kInvalidState);
  EXPECT(error([](Emitter& e) {
           e.BeginMapping();
           e.String("a");
           e.EndMapping();
         }) == EmitError::kInvalidState);
  EXPECT(error([](Emitter& e) {
           e.BeginSequence();
           e.EndMapping();
         }) == EmitError::kInvalidState);
  EXPECT(error([](Emitter& e) { e.String("\xC3"); }) ==
         EmitError::kInvalidUtf8);
  EXPECT(error([](Emitter& e) { e.String("a", {"a b", ""}); }) ==
         EmitError::kInvalidArgument);
  EXPECT(error([](Emitter& e) { e.Alias(""); }) ==
         EmitError::kInvalidArgument);
  EXPECT(error([](Emitter& e) { e.RawScalar("a: b"); }) ==
         EmitError::kInvalidArgument);
  EXPECT(error([](Emitter& e) {
           e.BeginDocument();
           e.Int(1);
           e.Int(2);
         }) == EmitError::kInvalidState);
  EXPECT(error([](Emitter& e) { e.EndDocument(); }) ==
         EmitError::kInvalidState);
  EXPECT(error([](Emitter& e) {
           for (int i = 0; i < 600; ++i) e.BeginSequence();
         }) == EmitError::kDepthExceeded);
  // After an error, calls fail and nothing more is written.
  std::string out;
  Emitter e(&out);
  e.BeginSequence();
  e.Int(1);
  EXPECT(!e.EndMapping());
  EXPECT(!e.Int(2));
  EXPECT(!e.EndSequence());
  EXPECT(!e.Finish());
  EXPECT(out.find('2') == std::string::npos);
  // A failing sink.
  struct FailSink {
    bool Write(const char*, size_t) { return false; }
  };
  igname::Emitter<FailSink> f{FailSink{}};
  f.Int(1);
  EXPECT(!f.Finish());
  EXPECT(f.result().error == EmitError::kSinkFailed);
}

// Output larger than the emitter's buffer, and writes larger than half of
// it, which go to the sink directly.
static void TestLargeOutput() {
  // Reads `out` back and returns the value of key "k".
  auto value_of = [](const std::string& out, std::string* value) {
    struct H : igname::BaseHandler {
      std::string* v;
      int n = 0;
      bool OnScalar(std::string_view s, igname::ScalarStyle,
                    const igname::NodeInfo&) {
        if (n++ == 1) v->assign(s);
        return true;
      }
    } h;
    h.v = value;
    return static_cast<bool>(igname::Parse(out, h));
  };
  const std::string big(100000, 'a');
  EXPECT_STR(EmitValue(big), "k: " + big + "\n");
  std::string lines;
  for (int i = 0; i < 20000; ++i) lines += "line " + std::to_string(i) + "\n";
  std::string v;
  EXPECT(value_of(EmitValue(lines), &v) && v == lines);
  // A keep literal with more trailing line breaks than the buffer holds.
  const std::string breaks = "x" + std::string(70000, '\n');
  EXPECT(value_of(EmitValue(breaks), &v) && v == breaks);
  const std::string quoted = std::string(40000, 'b') + "'" + big;
  EXPECT(value_of(EmitValue(quoted), &v) && v == quoted);
  // Chunked output matches, and arrives in chunks of at most 64 KiB (except
  // for single large writes).
  struct ChunkSink {
    std::string* out;
    size_t* max_chunk;
    size_t* writes;
    bool Write(const char* d, size_t n) {
      out->append(d, n);
      if (n > *max_chunk) *max_chunk = n;
      ++*writes;
      return true;
    }
  };
  auto many = [](auto& e) {
    e.BeginSequence();
    for (int i = 0; i < 50000; ++i) {
      e.BeginMapping();
      e.String("id");
      e.Int(i);
      e.String("name");
      e.String("item " + std::to_string(i));
      e.EndMapping();
    }
    e.EndSequence();
    return e.Finish();
  };
  std::string direct, chunked;
  size_t max_chunk = 0, writes = 0;
  {
    Emitter e(&direct);
    EXPECT(many(e));
  }
  {
    igname::Emitter<ChunkSink> e{ChunkSink{&chunked, &max_chunk, &writes}};
    EXPECT(many(e));
  }
  EXPECT(direct.size() > (1u << 20));
  EXPECT(chunked == direct);
  EXPECT(max_chunk <= (64u << 10));
  EXPECT(writes > 10);
  // A sink that fails after some output.
  struct FailLater {
    size_t* left;
    bool Write(const char*, size_t n) {
      if (n > *left) return false;
      *left -= n;
      return true;
    }
  };
  size_t left = 100000;
  igname::Emitter<FailLater> f{FailLater{&left}};
  EXPECT(!many(f));
  EXPECT(f.result().error == igname::EmitError::kSinkFailed);
}

// A sink that calls back into the emitter gets failed calls that change
// nothing, instead of corrupting the buffer being written.
static void TestReentrantSink() {
  struct ReSink;
  using ReEmitter = igname::Emitter<ReSink>;
  struct ReSink {
    std::string* out;
    ReEmitter** emitter;
    int* nested_ok;
    bool Write(const char* d, size_t n) {
      ReEmitter* e = *emitter;
      if (e->String(std::string(30000, 'z'))) ++*nested_ok;
      if (e->Double(1.5)) ++*nested_ok;
      if (e->BeginSequence()) ++*nested_ok;
      if (e->Finish()) ++*nested_ok;
      e->Reset();
      out->append(d, n);
      return true;
    }
  };
  std::string out;
  ReEmitter* self = nullptr;
  int nested_ok = 0;
  ReEmitter e(ReSink{&out, &self, &nested_ok});
  self = &e;
  e.BeginSequence();
  for (int i = 0; i < 5000; ++i) e.String(std::string(20, 'a'));
  e.EndSequence();
  EXPECT(e.Finish());
  EXPECT(nested_ok == 0);
  std::string expected;
  for (int i = 0; i < 5000; ++i) expected += "- " + std::string(20, 'a') + "\n";
  EXPECT(out == expected);
}

// Arguments may point into the output string, which writing can move.
static void TestArgumentsInOutput() {
  // Writes a document made from `*src` (and its first bytes as anchor, tag
  // and alias) to `out`. Each argument is a view of `*src` taken just before
  // the call: when `src` is `out`, earlier calls may have moved it.
  auto write = [](std::string* out, const std::string* src) {
    auto text = [&](size_t pos, size_t n) {
      return std::string_view(*src).substr(pos, n);
    };
    const size_t size = src->size();
    Emitter e(out);
    return e.BeginSequence(igname::CollectionStyle::kBlock,
                           {text(0, 3), {}}) &&
           e.String(text(0, size), {text(1, 2), text(0, 4)}) &&
           e.Alias(text(0, 3)) && e.EndSequence() && e.Finish();
  };
  std::string out(100, 'p');
  std::string expected = out;
  // Each document holds all the output so far, so the string grows past
  // what it can hold several times.
  for (int i = 0; i < 14; ++i) {
    const std::string copy = expected;
    EXPECT(write(&expected, &copy));
    EXPECT(write(&out, &out));
  }
  EXPECT(out.size() > (1u << 20));
  EXPECT(out == expected);
}

// With a raised max_depth, indentation can exceed the 64 KiB buffer.
static void TestDeepIndentation() {
  igname::EmitOptions opts;
  opts.indent = 9;
  opts.max_depth = 100000;
  const int depth = 7300;  // the innermost key is indented by 65,691
  std::string expected;
  for (int i = 0; i < depth; ++i) {
    expected += std::string(9 * i, ' ') + (i + 1 < depth ? "k:\n" : "k: v\n");
  }
  EXPECT_STR(Emit(
                 [&](Emitter& e) {
                   for (int i = 0; i < depth; ++i) {
                     e.BeginMapping();
                     e.String("k");
                   }
                   e.String("v");
                   for (int i = 0; i < depth; ++i) e.EndMapping();
                 },
                 opts),
             expected);
  // Compact sequences ("- - - ...") and a literal scalar inside them.
  opts = {};
  opts.max_depth = 100000;
  const int levels = 33000;
  const std::string out = Emit(
      [&](Emitter& e) {
        for (int i = 0; i < levels; ++i) e.BeginSequence();
        e.String("a\nb");
        e.String("x");
        for (int i = 0; i < levels; ++i) e.EndSequence();
      },
      opts);
  std::string seq;
  for (int i = 0; i < levels; ++i) seq += "- ";
  const std::string body(2 * levels, ' ');
  EXPECT_STR(out, seq + "|-\n" + body + "a\n" + body + "b\n" +
                      std::string(2 * (levels - 1), ' ') + "- x\n");
}

// MayResolveToNonString() must accept every first character of a plain
// scalar that the core schema resolves to something other than a string.
static void TestNonStringPrefilter() {
  const char* suffixes[] = {"", "1", "0", ".5", "e3", "x1F", "o17", "inf",
                            "Inf", "nan", "ull", "ULL", "rue", "RUE", "alse",
                            "ALSE", "~", ".", "_1", "b1"};
  for (int c = 0; c < 256; ++c) {
    for (const char* suffix : suffixes) {
      const std::string s = std::string(1, static_cast<char>(c)) + suffix;
      if (igname::ResolvePlainScalar(s).kind != igname::ScalarKind::kString) {
        EXPECT(igname::detail::MayResolveToNonString(static_cast<char>(c)));
      }
    }
  }
}

// AnalyzeString() skips bytes 8 at a time, and checks strings of 4 to 7
// bytes and the tails of longer ones with overlapping words. Every byte, and
// every pair of bytes, must be seen as AnalyzeString<false>() (which examines
// every byte) sees it, wherever it falls.
static void TestAnalyzeStringSkip() {
  const auto equal = [](const igname::detail::StringAnalysis& a,
                        const igname::detail::StringAnalysis& b) {
    return a.plain_block == b.plain_block && a.plain_flow == b.plain_flow &&
           a.newline == b.newline && a.escape == b.escape &&
           a.non_ascii == b.non_ascii;
  };
  // non_ascii and escape, computed directly.
  const auto check = [](std::string_view s,
                        const igname::detail::StringAnalysis& a) {
    bool non_ascii = false, escape = false;
    const auto at = [&](size_t i) -> uint8_t {
      return i < s.size() ? static_cast<uint8_t>(s[i]) : 0;
    };
    for (size_t i = 0; i < s.size(); ++i) {
      const uint8_t c = at(i), c1 = at(i + 1), c2 = at(i + 2);
      if (c >= 0x80) non_ascii = true;
      if ((c < 0x20 && c != '\t' && c != '\n') || c == 0x7F ||
          (c == 0xC2 && c1 <= 0x9F) ||  // as the emitter: also invalid UTF-8
          (c == 0xE2 && c1 == 0x80 && (c2 == 0xA8 || c2 == 0xA9)) ||
          (c == 0xEF && c1 == 0xBB && c2 == 0xBF) ||
          (c == 0xEF && c1 == 0xBF && (c2 == 0xBE || c2 == 0xBF))) {
        escape = true;
      }
    }
    return a.non_ascii == non_ascii && a.escape == escape;
  };
  // The copying variant must also copy exactly the string.
  char copy[64];
  const auto same = [&](std::string_view s) {
    const auto b = igname::detail::AnalyzeString<false>(s);
    memset(copy, 0x5A, sizeof(copy));
    const auto c = igname::detail::AnalyzeString<true, true>(s, copy + 1);
    return equal(igname::detail::AnalyzeString(s), b) && equal(c, b) &&
           check(s, b) && memcmp(copy + 1, s.data(), s.size()) == 0 &&
           copy[0] == 0x5A && copy[s.size() + 1] == 0x5A;
  };
  bool ok = true;
  // One byte at every position of strings of 1 to 40 bytes.
  for (int c = 0; c < 256 && ok; ++c) {
    for (size_t len = 1; len <= 40 && ok; ++len) {
      for (size_t k = 0; k < len && ok; ++k) {
        std::string s(len, 'a');
        s[k] = static_cast<char>(c);
        ok = same(s);
      }
    }
  }
  // Two adjacent bytes at every position of strings of 2 to 9, 16 and 17
  // bytes: the short and tail windows, and the 8-byte loop.
  for (int c = 0; c < 256 && ok; ++c) {
    for (int d = 0; d < 256 && ok; ++d) {
      for (size_t len : {2, 3, 4, 5, 6, 7, 8, 9, 16, 17}) {
        for (size_t k = 0; k + 2 <= len && ok; ++k) {
          std::string s(len, 'a');
          s[k] = static_cast<char>(c);
          s[k + 1] = static_cast<char>(d);
          ok = same(s);
        }
      }
    }
  }
  // Three bytes starting with a lead byte (or a continuation byte), at
  // every position of strings of 3 to 9 and 17 bytes.
  for (int c : {0x80, 0xC2, 0xC3, 0xD0, 0xE2, 0xE3, 0xEF, 0xF0}) {
    for (int d = 0; d < 256 && ok; ++d) {
      for (int e = 0; e < 256 && ok; ++e) {
        for (size_t len : {3, 4, 5, 6, 7, 8, 9, 17}) {
          for (size_t k = 0; k + 3 <= len && ok; ++k) {
            std::string s(len, 'a');
            s[k] = static_cast<char>(c);
            s[k + 1] = static_cast<char>(d);
            s[k + 2] = static_cast<char>(e);
            ok = same(s);
          }
        }
      }
    }
  }
  EXPECT(ok);
}

// Strings with every kind of special case for choosing a style.
static const char* const kTestStrings[] = {
    "", "a", "true", "False", "NULL", "~", "-", "--", "---", "- -", "?",
    "? a", ":", "::", "a:", ":a", "a: b", "a :b", "#", "a #", "a#", "[", "]",
    "{", "}", ",", "a,b", "a, b", "&", "*", "!", "|", ">", "'", "\"", "%",
    "@", "`", " ", "  a", "a  ", "\t", "a\tb", "\ta", "a\n", "\na", "a\n\nb",
    "\n\n", " \n", "a\n ", "a \nb", "\n a", "  \n  b", "1", "-1", "+1", ".5",
    "1e3", "0o17", "0x", "0xG", ".inf", "-.Inf", ".NaN", "1.", "1_000",
    "12:30", "2001-12-14t21:59:43.10-05:00", "yes", "No", "on", "OFF", "y",
    "<<", "=", "...", "... a", "--- a", "a\x01", "\x7F", "\xC2\x85",
    "\xC2\xA0", "\xE2\x80\xA8", "\xEF\xBB\xBF", "\xEF\xBF\xBF",
    "\xF0\x9F\x98\x80", "a'b", "'a", "a\\b", "\\", "\"a\nb\"", "-\n-",
    "a\r\nb", "a\rb", "#\n#", "a\n#b", "a\n- b", "a\n---\nb", "a\n...\nb",
    "\xC3\xA9t\xC3\xA9", "!a", "&a", "*a",
};

static void TestStringRoundTrips() {
  igname::EmitOptions ascii;
  ascii.escape_non_ascii = true;
  for (const char* s : kTestStrings) {
    ExpectStringRoundTrip(s);
    ExpectStringRoundTrip(s, ascii);
  }
  ExpectStringRoundTrip(std::string_view("\0", 1));
}

// Key(PrepareKey(s)) writes exactly what String(s) writes, in block and flow
// mappings, with every option that affects keys, and falls back to String()
// where the prepared form does not apply.
static void TestPreparedKeys() {
  std::vector<std::string> keys(std::begin(kTestStrings),
                                std::end(kTestStrings));
  keys.push_back(std::string("\0", 1));
  keys.push_back(std::string(1019, 'k'));  // implicit (1019 + 4 bytes)
  keys.push_back(std::string(1021, 'k'));  // explicit "?"
  keys.push_back(std::string(1010, 'k') + "'");  // explicit once quoted
  keys.push_back("\xC3");  // invalid UTF-8
  keys.push_back("a\xC3");
  // Writes s as a key in a block mapping, a flow mapping, a sequence (not a
  // key position) and at the top level.
  const auto write = [](igname::Emitter<>& e, const auto& key) {
    e.BeginMapping();
    key();
    e.Int(1);
    e.String("flow");
    e.BeginMapping(igname::CollectionStyle::kFlow);
    key();
    e.Int(2);
    key();
    e.BeginSequence();
    key();
    e.EndSequence();
    e.EndMapping();
    e.String("seq");
    e.BeginSequence();
    key();
    e.EndSequence();
    e.EndMapping();
    key();
    return e.Finish();
  };
  for (int flags = 0; flags < 4; ++flags) {
    igname::EmitOptions options;
    options.escape_non_ascii = flags & 1;
    options.quote_yaml11 = flags & 2;
    igname::EmitOptions other = options;
    other.quote_yaml11 = !options.quote_yaml11;
    for (const std::string& key : keys) {
      std::string want, got, got_other;
      igname::Emitter<> a(&want, options);
      const bool want_ok = write(a, [&] { a.String(key); });
      igname::Emitter<> b(&got, options);
      const igname::PreparedKey k = b.PrepareKey(key);
      EXPECT(k.text() == key);
      const bool got_ok = write(b, [&] { b.Key(k); });
      EXPECT(want_ok == got_ok);
      EXPECT(a.result().error == b.result().error);
      EXPECT(a.ascii_only() == b.ascii_only());
      EXPECT_STR(got, want);
      // Prepared with other options: Key() falls back to String().
      igname::Emitter<> c(&got_other, options);
      const igname::PreparedKey ko = igname::Emitter<>(&got_other, other)
                                         .PrepareKey(key);
      write(c, [&] { c.Key(ko); });
      EXPECT_STR(got_other, want);
    }
  }
  // A default-constructed key is the empty string.
  std::string want, got;
  igname::Emitter<> a(&want), b(&got);
  write(a, [&] { a.String(""); });
  write(b, [&] { b.Key(igname::PreparedKey()); });
  EXPECT(got == want);
}

// Keys written plain are remembered and written again without being
// examined. One emitter's output must equal that of fresh emitters (whose
// cache is empty) document by document: for every test string, as a key in
// block and flow mappings, through String() and the parser, after many
// different keys (so that the cache backs off) and with every option that
// affects keys.
static void TestKeyCache() {
  std::vector<std::string> keys(std::begin(kTestStrings),
                                std::end(kTestStrings));
  for (int i = 0; i < 600; ++i) keys.push_back("key" + std::to_string(i));
  for (const char* s : kTestStrings) keys.push_back(s);
  keys.push_back(std::string(32, 'k'));
  keys.push_back(std::string(33, 'k'));
  // A document with `key` in a block mapping and a flow mapping.
  const auto document = [](Emitter& e, const std::string& key, int which) {
    e.BeginDocument();
    if (which == 0) {
      e.BeginMapping();
      e.String(key);
      e.Int(1);
      e.EndMapping();
    } else {
      e.BeginMapping(igname::CollectionStyle::kFlow);
      e.String(key);
      e.Int(2);
      e.EndMapping();
    }
    e.EndDocument();
  };
  for (int flags = 0; flags < 4; ++flags) {
    igname::EmitOptions options;
    options.escape_non_ascii = flags & 1;
    options.quote_yaml11 = flags & 2;
    options.explicit_document_start = true;
    std::string all, want;
    Emitter e(&all, options);
    for (int round = 0; round < 3; ++round) {
      for (const std::string& key : keys) {
        for (int which = 0; which < 2; ++which) {
          document(e, key, which);
          std::string one;
          Emitter fresh(&one, options);
          document(fresh, key, which);
          fresh.Finish();
          want += one;
        }
      }
    }
    e.Finish();
    EXPECT(all == want);
    // Through the parser: plain keys stay plain where String() quotes.
    const char* documents[] = {
        "{yes: 1}", "{\"yes\": 1}", "yes: 1", "'yes': 1", "a,b: 1",
        "{\"a,b\": 1}", "'1': 1", "1: 1", "[{a,b: 1}]",
    };
    std::string input, separately;
    for (int i = 0; i < 3; ++i) {
      for (const char* d : documents) {
        input += "---\n";
        input += d;
        input += "\n";
        std::string one;
        Emitter fresh(&one, options);
        EXPECT(igname::Parse(d, fresh) && fresh.Finish());
        separately += one;
      }
    }
    std::string reformatted;
    Emitter r(&reformatted, options);
    EXPECT(igname::Parse(input, r) && r.Finish());
    EXPECT_STR(reformatted, separately);
  }
}

// --- Suite round trip -------------------------------------------------------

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

static void SuiteRoundTrip(const fs::path& root, bool verbose) {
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

  igname::EmitOptions option_sets[4];
  option_sets[1].indent = 4;
  option_sets[1].indent_sequences = false;
  option_sets[2].escape_non_ascii = true;
  option_sets[2].explicit_document_start = true;
  option_sets[3].indent = 1;
  option_sets[3].explicit_document_end = true;
  option_sets[3].quote_yaml11 = false;

  int cases = 0, failed = 0;
  for (const auto& [id, dir] : tests) {
    if (fs::exists(dir / "error")) continue;
    std::string input;
    if (!ReadFile(dir / "in.yaml", &input)) continue;
    std::string expected;
    if (!CanonicalEvents(input, &expected)) continue;  // suite.cc reports it
    ++cases;
    for (size_t o = 0; o < std::size(option_sets); ++o) {
      std::string out1, out2, events, err;
      const char* problem = nullptr;
      if (!Reformat(input, option_sets[o], &out1, &err)) {
        problem = "emit failed";
      } else if (!CanonicalEvents(out1, &events)) {
        problem = "output does not parse";
      } else if (events != expected) {
        problem = "events differ";
      } else if (!Reformat(out1, option_sets[o], &out2, &err)) {
        problem = "re-emit failed";
      } else if (out2 != out1) {
        problem = "not idempotent";
      }
      ++checks;
      if (problem) {
        ++failures;
        ++failed;
        fprintf(stderr, "%s (options %zu): %s %s\n", id.c_str(), o, problem,
                err.c_str());
        if (verbose) {
          fprintf(stderr,
                  "--- input:\n%s--- output:\n%s--- expected:\n%s--- "
                  "actual:\n%s",
                  input.c_str(), out1.c_str(), expected.c_str(),
                  events.c_str());
        }
      }
    }
  }
  printf("suite round trip: %d cases x %zu option sets, %d failures\n", cases,
         std::size(option_sets), failed);
}

// Reset() makes an emitter behave as a new one with the same sink and
// options: after documents of every kind, after errors and in the middle of
// a document, the next document must come out exactly as from a fresh
// emitter (output, error and ascii_only()).
static void TestReset() {
  using Doc = void (*)(Emitter&);
  const Doc docs[] = {
      [](Emitter& e) {
        e.BeginMapping();
        e.String("name");
        e.String("app");
        e.String("ports");
        e.BeginSequence(igname::CollectionStyle::kFlow);
        e.Int(80);
        e.Int(443);
        e.EndSequence();
        e.String("text");
        e.String("line one\nline two\n");
        e.EndMapping();
      },
      [](Emitter& e) { e.String("caf\xC3\xA9"); },
      [](Emitter& e) {
        e.BeginSequence();
        e.Double(1.5);
        e.Null();
        e.Bool(true);
        e.String("yes");
        e.Alias("a");
        e.EndSequence();
      },
      [](Emitter& e) {  // two documents
        e.String("one");
        e.BeginMapping();
        e.String("k", {"anchor", "tag:yaml.org,2002:str"});
        e.BeginMapping();
        e.EndMapping();
        e.EndMapping();
      },
      [](Emitter& e) {
        e.BeginDocument();
        e.String("explicit");
        e.EndDocument();
      },
      [](Emitter& e) {  // compact nested sequences
        e.BeginSequence();
        e.BeginSequence();
        e.Int(1);
        e.BeginSequence();
        e.Int(2);
        e.EndSequence();
        e.EndSequence();
        e.EndSequence();
      },
      [](Emitter& e) { e.String("\xC3"); },  // error: invalid UTF-8
      [](Emitter& e) {                       // error: invalid state
        e.BeginMapping();
        e.EndSequence();
      },
      [](Emitter& e) {  // error: too deep
        for (int i = 0; i < 600; ++i) e.BeginSequence();
      },
      [](Emitter& e) {  // unfinished (Finish() reports the error)
        e.BeginMapping();
        e.String("key");
      },
  };
  igname::EmitOptions indented;
  indented.indent = 4;
  indented.explicit_document_start = true;
  for (const igname::EmitOptions& options : {igname::EmitOptions(), indented}) {
    std::string out;
    Emitter reused(&out, options);
    // Every document after every other one (including itself).
    for (Doc before : docs) {
      for (Doc doc : docs) {
        out.clear();
        reused.Reset();
        before(reused);
        reused.Finish();
        out.clear();
        reused.Reset();
        doc(reused);
        const bool ok = reused.Finish();
        std::string want;
        Emitter fresh(&want, options);
        doc(fresh);
        const bool fresh_ok = fresh.Finish();
        EXPECT(ok == fresh_ok);
        EXPECT(reused.result().error == fresh.result().error);
        EXPECT(reused.ascii_only() == fresh.ascii_only());
        EXPECT_STR(out, want);
      }
    }
    // In the middle of a document, with a partial line and indentation left
    // over (nothing has been written to the sink yet).
    const Doc partial[] = {
        [](Emitter& e) {
          e.BeginMapping();
          e.String("half");
          e.BeginSequence();
        },
        [](Emitter& e) {
          e.BeginMapping();
          e.String("a");
          e.BeginMapping();
          e.String("b");
          e.BeginSequence();
          e.BeginSequence();
          e.String("deep");
        },
        [](Emitter& e) {
          e.BeginSequence(igname::CollectionStyle::kFlow);
          e.String("flow");
        },
    };
    for (Doc before : partial) {
      for (Doc doc : docs) {
        out.clear();
        reused.Reset();
        before(reused);
        reused.Reset();
        doc(reused);
        reused.Finish();
        std::string want;
        Emitter fresh(&want, options);
        doc(fresh);
        fresh.Finish();
        EXPECT_STR(out, want);
      }
    }
  }
}

int main(int argc, char** argv) {
  TestScalarStyles();
  TestLiterals();
  TestNumbers();
  TestCollections();
  TestProperties();
  TestDocuments();
  TestErrors();
  TestStringRoundTrips();
  TestLargeOutput();
  TestDeepIndentation();
  TestReentrantSink();
  TestArgumentsInOutput();
  TestNonStringPrefilter();
  TestAnalyzeStringSkip();
  TestPreparedKeys();
  TestKeyCache();
  TestReset();
  bool verbose = false;
  for (int i = 1; i < argc; ++i) {
    if (std::string_view(argv[i]) == "-v") verbose = true;
  }
  for (int i = 1; i < argc; ++i) {
    if (std::string_view(argv[i]) != "-v") SuiteRoundTrip(argv[i], verbose);
  }
  printf("%d checks, %d failures\n", checks, failures);
  return failures == 0 ? 0 : 1;
}
