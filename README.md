# igname

*Igname* is Italian for "yam", a nod to YAML. It is pronounced
**EE-nyah-meh** (IPA /ˈiɲ.ɲa.me/): the stress falls on the first syllable,
and "gn" sounds like the "ny" in "canyon" (or the Spanish "ñ").

A small, fast, exception-free YAML 1.2 parser in a single C++20 header,
written to be vendored into Node.js (and anything else with the same
constraints).

* **Event based.** igname reports the document as a stream of events to a
  handler passed as a template parameter. It never builds a tree of its own,
  so a binding can create its native values (for example V8 objects) directly
  from the events, without an intermediate copy of the document.
* **Spec compliant.** Passes all 402 cases of the official
  [YAML test suite](https://github.com/yaml/yaml-test-suite) (event streams
  and error cases), and all 279 JSON cases using the bundled core schema
  resolver.
* **Fast.** Roughly 400-1400 MiB/s on typical inputs (see
  [Benchmarks](#benchmarks)), using portable word-at-a-time scanning and
  zero-copy scalars.
* **Embeddable.** No exceptions, no RTTI, no allocations per event, no global
  state, no platform-specific code. Optional use of
  [simdutf](https://github.com/simdutf/simdutf) and
  [fast_float](https://github.com/fastfloat/fast_float).

## Usage

```cpp
#include <igname/igname.hpp>

struct Handler : igname::BaseHandler {
  bool OnMappingStart(igname::CollectionStyle, const igname::NodeInfo&);
  bool OnMappingEnd();
  bool OnSequenceStart(igname::CollectionStyle, const igname::NodeInfo&);
  bool OnSequenceEnd();
  bool OnScalar(std::string_view value, igname::ScalarStyle style,
                const igname::NodeInfo& info);
  bool OnAlias(std::string_view anchor, const igname::Mark& mark);
};

Handler handler;
igname::Result result = igname::Parse(input, handler);
if (!result) {
  // result.error, result.message, result.line, result.column
}
```

Handlers derive from `igname::BaseHandler` and shadow the methods they need
(dispatch is static). The full set of events is:

| Method | Event |
| --- | --- |
| `OnStreamStart()` / `OnStreamEnd()` | start and end of input |
| `OnDocumentStart(bool explicit_start)` / `OnDocumentEnd(bool explicit_end)` | each document (`---` / `...` present) |
| `OnMappingStart(style, info)` / `OnMappingEnd()` | a mapping; its children alternate key, value |
| `OnSequenceStart(style, info)` / `OnSequenceEnd()` | a sequence |
| `OnScalar(value, style, info)` | a scalar |
| `OnAlias(name, mark)` | an alias (`*name`) |

`NodeInfo` carries the node's anchor, its fully resolved tag (for example
`tag:yaml.org,2002:str`, or `!` for the non-specific tag; empty when the node
is untagged) and its position. Every method returns `bool`; returning `false`
stops parsing immediately with `Error::kAborted`, which is how an embedder
bails out when, say, a JavaScript exception is pending.

### Lifetimes

String views passed to the handler are valid only during the call. Scalars
are slices of the input whenever possible (plain single-line scalars and
quoted scalars without escapes or line folding); otherwise they point into a
scratch buffer that is reused for the next scalar.

### Input

`Parse()` accepts UTF-8 (with or without a byte order mark), UTF-16 and
UTF-32, detected as described in YAML 1.2 section 5.2. Malformed input
produces `Error::kInvalidEncoding`; C0 control characters other than tab and
line breaks produce `Error::kInvalidCharacter`. CRLF and CR line breaks are
normalized to LF. An input copy is made only when transcoding or normalizing
line breaks.

### Errors

`Result` holds an `Error` code, a static message, and the 1-based line and
column (in code points) of the error. `ParseOptions::max_depth` (default 512)
bounds collection nesting, and with it the parser's recursion; exceeding it
produces `Error::kDepthExceeded`.

### Core schema

igname reports scalars as text. `igname::ResolveScalar()` applies the YAML
1.2 core schema: untagged plain scalars are matched against the null, bool,
int and float patterns, other untagged scalars are strings, and the core
schema tags (`!!null`, `!!bool`, `!!int`, `!!float`, `!!str`) force a type
(returning `ResolveStatus::kInvalid` when the value does not match, for
example `!!int abc`). Integers that do not fit in `int64_t` are reported with
`overflow` set, so a binding can create a big integer from the source text.

```cpp
igname::ScalarValue v;
switch (igname::ResolveScalar(value, style, info.tag, &v)) {
  case igname::ResolveStatus::kOk:         /* use v.kind, v.integer, ... */
  case igname::ResolveStatus::kInvalid:    /* e.g. !!int abc */
  case igname::ResolveStatus::kUnknownTag: /* application-specific tag */
}
```

## Building

The library is the single header `include/igname/igname.hpp`. Optional
dependencies, enabled by defining a macro before including it:

| Macro | Effect |
| --- | --- |
| `IGNAME_USE_SIMDUTF` | validate UTF-8 with simdutf (`simdutf.h`) |
| `IGNAME_USE_FAST_FLOAT` | parse floats with fast_float (`fast_float/fast_float.h`) |

Without fast_float, floats are parsed with `std::from_chars` where the
standard library provides it for floating point, and with `strtod` otherwise
(note that `strtod` honors `LC_NUMERIC`).

Tests, tools and benchmarks build with CMake:

```sh
test/fetch-suite.sh        # downloads the YAML test suite data
cmake -B build -G Ninja && ninja -C build
ctest --test-dir build     # suite, unit and JSON tests
```

CMake options: `-DIGNAME_SIMDUTF_DIR=...`, `-DIGNAME_FAST_FLOAT_DIR=...`,
`-DIGNAME_SANITIZE=ON` (ASan and UBSan). The libFuzzer harness is
`test/fuzz.cc` (target `igname_fuzz`, clang only). `igname_events` prints the
event stream of a file in the test suite's notation and `igname_json` converts
YAML to JSON using the core schema.

## Benchmarks

`igname_bench` measures generated 8 MiB corpora with three handlers: parsing
only (`events`), parsing and resolving every scalar with the core schema
(`resolve`), and additionally building a heap-allocated tree (`tree`, a
stand-in for the work a binding does). Clang 22, `-O2`, x86-64, no optional
dependencies, MiB/s (run to run variation is about 5-10%):

| Input | events | resolve | tree |
| --- | ---: | ---: | ---: |
| Kubernetes manifests | 566 | 476 | 192 |
| CI workflows | 550 | 478 | 210 |
| JSON-like flow data | 382 | 280 | 111 |
| Text (quoted, folded and literal scalars) | 1418 | 1414 | 778 |

Building values costs more than parsing: in an embedding such as a
JavaScript binding, object creation is likely to dominate.

### Optional dependencies

* **simdutf** matters for non-ASCII input. On ASCII the built-in input check,
  which examines eight bytes at a time, never needs to validate UTF-8, so
  simdutf makes no difference. On a 5 MB document of mostly CJK, Cyrillic and
  Greek text, parsing went from 336 to 1058 MiB/s with simdutf, because the
  built-in validator handles multi-byte characters one at a time.
* **fast_float** makes no measurable difference where the standard library
  implements `std::from_chars` for floating point (libstdc++ 12 and later use
  a comparable algorithm). It matters where igname falls back to `strtod`, such
  as older libc++ versions: core schema resolution of the JSON-like corpus
  was 9% slower with `strtod` (249 vs. 274 MiB/s), and `strtod` depends on
  the process locale. Enabling it gives the same behavior on every platform.

### Compared with libyaml

For context, [libyaml](https://github.com/yaml/libyaml) 0.2.5 (the most
recent release) was measured on the same machine and corpora. Both were built
with Clang 22 at `-O2`, and both parsed the same files and reported the same
number of events. The libyaml harness pulls each event with
`yaml_parser_parse()` and frees it, the least work its API allows. The igname
numbers are for the `events` handler. MiB/s, best of 10 runs:

| Input | libyaml | igname |
| --- | ---: | ---: |
| Kubernetes manifests | 82 | 550 |
| CI workflows | 83 | 539 |
| JSON-like flow data | 63 | 382 |
| Text (quoted, folded and literal scalars) | 150 | 1408 |
| Non-ASCII text (5 MiB) | 96 | 343 (983 with simdutf) |

How to read these numbers:

* **The two libraries do different amounts of work per event.** libyaml
  hands out self-contained events: it allocates and copies every scalar,
  anchor and tag, so events can be kept after the call returns. igname passes
  slices of the input that are valid only during the callback, and leaves any
  copying to the handler. Much of the difference comes from this design
  choice, and a handler that copies every value gives some of it back.
* **They target different specifications.** libyaml implements YAML 1.1
  (recent releases accept `%YAML 1.2` documents) and igname implements YAML
  1.2. The two differ in a few edge cases.
* **They have different scope.** libyaml also provides an emitter and a token
  API. igname only parses.
* **libyaml is mature.** It has been in wide use for many years, including
  as the parser behind PyYAML and Ruby's Psych, and is fuzzed continuously.
  igname is new.
* **The corpora are synthetic** and come from igname's own benchmark. Real
  documents vary, and so will the ratios. The numbers come from a single
  x86-64 machine.
* **Parsing is rarely the bottleneck.** As the `tree` column above shows,
  building values typically costs more than parsing, so the end-to-end
  difference in an application is much smaller than these ratios suggest.

## Behavior notes

* igname is an event parser: it does not detect duplicate mapping keys or
  resolve aliases. Both are the handler's job, since the right behavior
  depends on the target representation.
* The explicit indentation indicator of a block scalar at document level is
  interpreted relative to column 0 (`--- |2` means two spaces), as libyaml
  does.
* Implicit keys are limited to 1024 characters by the specification; igname
  looks for the `:` of an implicit key within 4096 bytes.
* Characters that YAML excludes from streams but that are harmless to
  process (C1 controls, DEL, U+FFFE and U+FFFF) are accepted.
* `%YAML 1.x` directives are accepted for any minor version; other major
  versions are rejected.

## License

MIT
