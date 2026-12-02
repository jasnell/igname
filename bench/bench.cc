// igname benchmark.
//
//   igname_bench [--iterations N] [--corpus NAME] [--handler NAME] [file ...]
//
// Without files, runs on generated corpora that resemble common YAML:
// Kubernetes manifests, CI workflows, JSON-like flow data, and text-heavy
// documents with quoted and block scalars. Each corpus is measured with
// three handlers:
//   events   parse only (no-op handler)
//   resolve  parse and resolve every scalar with the core schema
//   tree     parse, resolve and build a heap-allocated tree, roughly the work
//            a binding does when it creates objects for each node

#include <igname/igname.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

// --- Corpora ----------------------------------------------------------------

struct Rng {
  uint64_t state = 0x9E3779B97F4A7C15ULL;
  uint64_t Next() {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
  }
  int Int(int n) { return static_cast<int>(Next() % n); }
  std::string Word() {
    static const char* kWords[] = {
        "alpha", "bravo",  "charlie", "delta",   "echo",   "foxtrot",
        "golf",  "hotel",  "india",   "juliet",  "kilo",   "lima",
        "metro", "nginx",  "redis",   "postgres", "api",   "worker",
        "cache", "ingress", "service", "frontend", "backend", "queue"};
    return kWords[Int(sizeof(kWords) / sizeof(kWords[0]))];
  }
};

std::string Kubernetes(size_t target) {
  Rng rng;
  std::string out;
  int i = 0;
  while (out.size() < target) {
    const std::string name = rng.Word() + "-" + std::to_string(i++);
    out += "---\napiVersion: apps/v1\nkind: Deployment\nmetadata:\n  name: " +
           name + "\n  namespace: " + rng.Word() +
           "\n  labels:\n    app: " + name + "\n    tier: " + rng.Word() +
           "\n    version: \"v" + std::to_string(rng.Int(9)) + "." +
           std::to_string(rng.Int(20)) + "\"\nspec:\n  replicas: " +
           std::to_string(1 + rng.Int(9)) +
           "\n  selector:\n    matchLabels:\n      app: " + name +
           "\n  template:\n    metadata:\n      labels:\n        app: " + name +
           "\n    spec:\n      containers:\n";
    for (int c = 0; c < 2; ++c) {
      out += "        - name: " + rng.Word() + "\n          image: registry." +
             rng.Word() + ".io/" + rng.Word() + ":" +
             std::to_string(rng.Int(30)) + "." + std::to_string(rng.Int(10)) +
             "\n          imagePullPolicy: IfNotPresent\n          ports:\n"
             "            - containerPort: " +
             std::to_string(1024 + rng.Int(60000)) +
             "\n              protocol: TCP\n          env:\n";
      for (int e = 0; e < 4; ++e) {
        out += "            - name: " + rng.Word() + "_" +
               std::to_string(rng.Int(100)) + "\n              value: \"" +
               rng.Word() + " " + rng.Word() + "\"\n";
      }
      out +=
          "          resources:\n            limits:\n              cpu: " +
          std::to_string(100 + rng.Int(900)) +
          "m\n              memory: " + std::to_string(64 + rng.Int(960)) +
          "Mi\n          readinessProbe:\n            httpGet:\n"
          "              path: /healthz\n              port: 8080\n"
          "            initialDelaySeconds: 5\n            enabled: true\n";
    }
  }
  return out;
}

std::string Workflow(size_t target) {
  Rng rng;
  std::string out = "name: CI\non:\n  push:\n    branches: [main]\n"
                    "  pull_request:\n    paths-ignore:\n      - '**.md'\n"
                    "jobs:\n";
  int i = 0;
  while (out.size() < target) {
    out += "  job-" + std::to_string(i++) + ":\n    runs-on: ${{ matrix.os }}\n"
           "    timeout-minutes: " + std::to_string(10 + rng.Int(50)) +
           "\n    strategy:\n      fail-fast: false\n      matrix:\n"
           "        os: [ubuntu-latest, macos-latest, windows-latest]\n"
           "        node: [20, 22, 24]\n    steps:\n"
           "      - uses: actions/checkout@v4\n        with:\n"
           "          persist-credentials: false\n"
           "      - name: Install " + rng.Word() + "\n        run: |\n"
           "          npm ci --ignore-scripts\n"
           "          npm run build -- --mode=" + rng.Word() + "\n"
           "          echo \"done\" >> $GITHUB_STEP_SUMMARY\n"
           "      - name: Test\n        env:\n          CI: true\n"
           "          RETRIES: " + std::to_string(rng.Int(5)) +
           "\n        run: npm test -- --shard=" +
           std::to_string(1 + rng.Int(4)) + "/4\n";
  }
  return out;
}

std::string Flow(size_t target) {
  Rng rng;
  std::string out = "[\n";
  int i = 0;
  while (out.size() < target) {
    out += "  {\"id\": " + std::to_string(i++) + ", \"name\": \"" + rng.Word() +
           " " + rng.Word() + "\", \"score\": " + std::to_string(rng.Int(1000)) +
           "." + std::to_string(rng.Int(100)) + ", \"active\": " +
           (rng.Int(2) ? "true" : "false") + ", \"tags\": [\"" + rng.Word() +
           "\", \"" + rng.Word() + "\"], \"parent\": null},\n";
  }
  out += "]\n";
  return out;
}

std::string Text(size_t target) {
  Rng rng;
  std::string out;
  int i = 0;
  while (out.size() < target) {
    out += "entry" + std::to_string(i++) + ":\n  title: \"The " + rng.Word() +
           " of " + rng.Word() + "\\t(" + std::to_string(rng.Int(2000)) +
           ")\\n\"\n  summary: >\n";
    for (int l = 0; l < 4; ++l) {
      out += "    ";
      for (int w = 0; w < 10; ++w) out += rng.Word() + " ";
      out += "\n";
    }
    out += "  body: |\n";
    for (int l = 0; l < 6; ++l) {
      out += "    ";
      for (int w = 0; w < 8; ++w) out += rng.Word() + " ";
      out += "\n";
    }
    out += "  note: 'it''s " + rng.Word() + "'\n  plain: " + rng.Word() + " " +
           rng.Word() + "\n    " + rng.Word() + " continued\n";
  }
  return out;
}

// --- Handlers ---------------------------------------------------------------

struct ResolveHandler : igname::BaseHandler {
  uint64_t checksum = 0;
  bool OnScalar(std::string_view value, igname::ScalarStyle style,
                const igname::NodeInfo& info) {
    igname::ScalarValue v;
    igname::ResolveScalar(value, style, info.tag, &v);
    checksum += static_cast<uint64_t>(v.kind) + value.size();
    return true;
  }
};

// A minimal DOM, standing in for the objects a binding would create.
struct Node {
  igname::ScalarKind kind = igname::ScalarKind::kNull;
  bool is_map = false, is_seq = false;
  double number = 0;
  int64_t integer = 0;
  std::string text;
  std::vector<std::shared_ptr<Node>> items;  // seq items, or map k/v pairs
};

struct TreeHandler : igname::BaseHandler {
  std::vector<std::shared_ptr<Node>> stack;
  std::vector<std::shared_ptr<Node>> documents;
  std::unordered_map<std::string, std::shared_ptr<Node>> anchors;

  void Add(std::shared_ptr<Node> node, std::string_view anchor) {
    if (!anchor.empty()) anchors[std::string(anchor)] = node;
    if (stack.empty()) {
      documents.push_back(std::move(node));
    } else {
      stack.back()->items.push_back(std::move(node));
    }
  }
  bool Start(const igname::NodeInfo& info, bool map) {
    auto node = std::make_shared<Node>();
    node->is_map = map;
    node->is_seq = !map;
    Add(node, info.anchor);
    stack.push_back(std::move(node));
    return true;
  }
  bool OnSequenceStart(igname::CollectionStyle, const igname::NodeInfo& info) {
    return Start(info, false);
  }
  bool OnMappingStart(igname::CollectionStyle, const igname::NodeInfo& info) {
    return Start(info, true);
  }
  bool OnSequenceEnd() {
    stack.pop_back();
    return true;
  }
  bool OnMappingEnd() {
    stack.pop_back();
    return true;
  }
  bool OnScalar(std::string_view value, igname::ScalarStyle style,
                const igname::NodeInfo& info) {
    auto node = std::make_shared<Node>();
    igname::ScalarValue v;
    igname::ResolveScalar(value, style, info.tag, &v);
    node->kind = v.kind;
    node->number = v.number;
    node->integer = v.integer;
    if (v.kind == igname::ScalarKind::kString) node->text.assign(value);
    Add(std::move(node), info.anchor);
    return true;
  }
  bool OnAlias(std::string_view name, const igname::Mark&) {
    auto it = anchors.find(std::string(name));
    Add(it == anchors.end() ? std::make_shared<Node>() : it->second, {});
    return true;
  }
};

// --- Driver -----------------------------------------------------------------

template <typename MakeHandler>
double Measure(const std::string& input, int iterations, MakeHandler make) {
  double best = 1e30;
  for (int i = 0; i < iterations; ++i) {
    auto handler = make();
    const auto start = std::chrono::steady_clock::now();
    igname::Result result = igname::Parse(input, handler);
    const double seconds = std::chrono::duration<double>(
                               std::chrono::steady_clock::now() - start)
                               .count();
    if (!result) {
      fprintf(stderr, "parse error: %s at %u:%u\n", result.message,
              result.line, result.column);
      exit(1);
    }
    best = std::min(best, seconds);
  }
  return input.size() / best / (1024.0 * 1024.0);
}

std::string only_handler;

void Run(const std::string& name, const std::string& input, int iterations) {
  auto want = [](const char* h) {
    return only_handler.empty() || only_handler == h;
  };
  const double events =
      want("events") ? Measure(input, iterations,
                               [] { return igname::BaseHandler(); })
                     : 0;
  const double resolve =
      want("resolve")
          ? Measure(input, iterations, [] { return ResolveHandler(); })
          : 0;
  const double tree =
      want("tree") ? Measure(input, iterations, [] { return TreeHandler(); })
                   : 0;
  printf("%-14s %8.1f KiB %10.1f %10.1f %10.1f\n", name.c_str(),
         input.size() / 1024.0, events, resolve, tree);
}

}  // namespace

int main(int argc, char** argv) {
  int iterations = 10;
  std::string only_corpus;
  std::vector<std::pair<std::string, std::string>> inputs;
  for (int i = 1; i < argc; ++i) {
    if (strcmp(argv[i], "--iterations") == 0 && i + 1 < argc) {
      iterations = atoi(argv[++i]);
      continue;
    }
    if (strcmp(argv[i], "--corpus") == 0 && i + 1 < argc) {
      only_corpus = argv[++i];
      continue;
    }
    if (strcmp(argv[i], "--handler") == 0 && i + 1 < argc) {
      only_handler = argv[++i];
      continue;
    }
    FILE* f = fopen(argv[i], "rb");
    if (!f) {
      perror(argv[i]);
      return 2;
    }
    std::string data;
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) data.append(buf, n);
    fclose(f);
    std::string name = argv[i];
    name = name.substr(name.find_last_of('/') + 1);
    inputs.emplace_back(name, std::move(data));
  }
  if (inputs.empty()) {
    const size_t size = 8 << 20;
    inputs.emplace_back("kubernetes", Kubernetes(size));
    inputs.emplace_back("workflow", Workflow(size));
    inputs.emplace_back("flow", Flow(size));
    inputs.emplace_back("text", Text(size));
    inputs.emplace_back("small-config", Kubernetes(2048));
  }
  printf("%-14s %12s %10s %10s %10s   (MiB/s, best of %d)\n", "input", "size",
         "events", "resolve", "tree", iterations);
  for (const auto& [name, data] : inputs) {
    if (only_corpus.empty() || only_corpus == name) {
      Run(name, data, iterations);
    }
  }
  return 0;
}
