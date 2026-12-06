#include "core/query_engine.hpp"
#include "core/graph.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <deque>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_set>
#include <variant>
#include <vector>

namespace qdcg::core {

namespace {

nlohmann::json to_json(NodeKind k) {
  switch (k) {
  case NodeKind::File:
    return "file";
  case NodeKind::Module:
    return "module";
  case NodeKind::Class:
    return "class";
  case NodeKind::Function:
    return "function";
  case NodeKind::Method:
    return "method";
  case NodeKind::Variable:
    return "variable";
  case NodeKind::Parameter:
    return "parameter";
  case NodeKind::Unspecified:
  default:
    return "unspecified";
  }
}

nlohmann::json to_json(EdgeKind k) {
  switch (k) {
  case EdgeKind::Contains:
    return "contains";
  case EdgeKind::Defines:
    return "defines";
  case EdgeKind::References:
    return "references";
  case EdgeKind::Calls:
    return "calls";
  case EdgeKind::Imports:
    return "imports";
  case EdgeKind::Inherits:
    return "inherits";
  case EdgeKind::Unspecified:
  default:
    return "unspecified";
  }
}

// find_def
struct Definition {
  std::string file;
  uint64_t start_line;
  uint64_t end_line;
  NodeKind kind;
  std::string qualified_name;
  std::optional<std::string> snippet;
};

struct FindDefResult {
  std::vector<Definition> defs;
};

nlohmann::ordered_json to_json(const FindDefResult &fdres) {
  nlohmann::ordered_json j = nlohmann::ordered_json::array(); // FindDefResult

  for (const auto &d : fdres.defs) {
    nlohmann::ordered_json jdef = {
        {"file", d.file},
        {"start_line", d.start_line},
        {"end_line", d.end_line},
        {"kind", to_json(d.kind)},
        {"qualified_name", d.qualified_name},
    }; // Definition

    if (d.snippet.has_value()) {
      jdef.push_back({"snippet", d.snippet});
    }

    j.push_back(std::move(jdef));
  }

  return j;
}

// find_refs
struct Reference {
  uint64_t line;
  EdgeKind kind;
  std::optional<std::string> snippet;
};

struct ReferencedFile {
  std::string file;
  std::vector<Reference> refs;
};

struct FindRefsResult {
  std::vector<ReferencedFile> referenced_files;
};

nlohmann::ordered_json to_json(const FindRefsResult &frres) {
  nlohmann::ordered_json j = nlohmann::ordered_json::array(); // FindRefsResult

  for (const auto &rf : frres.referenced_files) {
    nlohmann::ordered_json jrf; // ReferencedFile

    jrf["file"] = rf.file;

    for (const auto &r : rf.refs) {
      nlohmann::ordered_json rfs = {
          {"line", r.line},
          {"kind", to_json(r.kind)},
      }; // Reference

      if (r.snippet.has_value()) {
        rfs["snippet"] = *r.snippet;
      }

      jrf["references"].push_back(std::move(rfs));
    }

    j.push_back(std::move(jrf));
  }

  return j;
}

// call_graph
struct CGNode {
  uint64_t id;
  std::string file;
  uint64_t line;
  std::string name;
  std::string qualified_name;
  NodeKind kind;
};

struct CGEdge {
  uint64_t src;
  uint64_t dst;
  EdgeKind kind;
};

struct CallGraphResult {
  std::vector<CGNode> nodes;
  std::vector<CGEdge> edges;
};

nlohmann::ordered_json to_json(const CallGraphResult &cgres) {
  nlohmann::ordered_json j = {
      {"nodes", nlohmann::ordered_json::array()},
      {"edges", nlohmann::ordered_json::array()},
  }; // CallGraphResult

  for (const auto &n : cgres.nodes) {
    nlohmann::ordered_json jn = {
        {"id", n.id},
        {"file", n.file},
        {"line", n.line},
        {"name", n.name},
        {"qualified_name", n.qualified_name},
        {"kind", to_json(n.kind)},
    }; // CGNode

    j["nodes"].push_back(std::move(jn));
  }

  for (const auto &e : cgres.edges) {
    nlohmann::ordered_json je = {
        {"src", e.src},
        {"dst", e.dst},
        {"kind", to_json(e.kind)},
    }; // CGEdge

    j["edges"].push_back(std::move(je));
  }

  return j;
}

// file_context
struct FCtxNode {
  uint64_t start_line;
  uint64_t end_line;
  std::string name;
  std::string qualified_name;
  NodeKind kind;
};

struct FileContextResult {
  std::vector<FCtxNode> nodes;
};

nlohmann::ordered_json to_json(const FileContextResult &fcres) {
  nlohmann::ordered_json j =
      nlohmann::ordered_json::object(); // FileContextResult

  for (const auto &n : fcres.nodes) {
    nlohmann::ordered_json jfcn = {
        {"start_line", n.start_line},
        {"end_line", n.end_line},
        {"name", n.name},
        {"qualified_name", n.qualified_name},
        {"kind", to_json(n.kind)},
    }; // FCtxNode

    j["nodes"].push_back(std::move(jfcn));
  }

  return j;
}

using ErrorResult = std::string;

struct QueryResponse {
  uint32_t format_version = kFormatVersion;
  std::string op;
  bool status;
  std::variant<FindDefResult, FindRefsResult, CallGraphResult,
               FileContextResult, ErrorResult>
      results;
};

nlohmann::ordered_json to_json(const QueryResponse &qres) {
  nlohmann::ordered_json j = nlohmann::ordered_json::object();

  j["format_version"] = qres.format_version;
  j["op"] = qres.op;
  j["status"] = qres.status;

  std::visit(
      [&](const auto &r) {
        using T = std::decay_t<decltype(r)>;

        if constexpr (std::is_same_v<T, ErrorResult>) {
          j["error"] = r;
        } else {
          j["results"] = to_json(r);
        }
      },
      qres.results);

  return j;
}
std::optional<std::string> get_snippet(const std::string &file_path,
                                       uint64_t start_line, uint64_t end_line,
                                       int64_t context) {
  if (context == -1)
    return std::nullopt;

  std::ifstream file(file_path);
  if (!file.is_open())
    return std::nullopt;

  std::vector<std::string> lines;
  std::string line;

  while (std::getline(file, line))
    lines.push_back(line);

  if (start_line == 0 || end_line < start_line || end_line > lines.size())
    return std::nullopt;

  uint64_t first = start_line;
  uint64_t last = end_line;

  if (context > 0) {
    first =
        start_line > static_cast<uint64_t>(context) ? start_line - context : 1;

    last = std::min(static_cast<uint64_t>(lines.size()),
                    end_line + static_cast<uint64_t>(context));
  }

  std::ostringstream result;

  for (uint64_t i = first; i <= last; ++i)
    result << lines[i - 1] << '\n';

  return result.str();
}

} // namespace

nlohmann::ordered_json QueryEngine::find_def(std::string_view symbol,
                                             int64_t context) const {
  std::vector<NodeId> candidates;

  auto exact = graph.find_exact(symbol);
  if (!exact.empty()) {
    candidates.assign(exact.begin(), exact.end());
  } else {
    auto fuzzy = graph.find_fuzzy(symbol);
    candidates.assign(fuzzy.begin(), fuzzy.end());
  }

  std::vector<Definition> defs;

  for (NodeId cnid : candidates) {
    auto node = graph.node(cnid);
    if (!node)
      continue;
    if (node->kind == NodeKind::File)
      continue;

    auto file = graph.file(node->file_id);
    if (!file)
      continue;

    defs.push_back(Definition{
        .file = file->path,
        .start_line = node->start_line,
        .end_line = node->end_line,
        .kind = node->kind,
        .qualified_name = node->qualified_name,
        .snippet =
            get_snippet(file->path, node->start_line, node->end_line, context),
    });
  }

  std::sort(defs.begin(), defs.end(), [&](const auto &a, const auto &b) {
    bool a_exact = a.qualified_name == symbol;
    bool b_exact = b.qualified_name == symbol;

    if (a_exact != b_exact)
      return a_exact;

    return a.qualified_name < b.qualified_name;
  });

  auto jres = to_json(QueryResponse{
      .op = "find_def",
      .status = true,
      .results = {FindDefResult{std::move(defs)}},
  });

  return jres;
}

nlohmann::ordered_json QueryEngine::find_refs(std::string_view symbol,
                                              int64_t context) const {
  std::vector<NodeId> targets;

  auto exact = graph.find_exact(symbol);
  if (!exact.empty()) {
    targets.assign(exact.begin(), exact.end());
  } else {
    auto fuzzy = graph.find_fuzzy(symbol);
    targets.assign(fuzzy.begin(), fuzzy.end());
  }

  struct SrcRef {
    std::uint64_t line;
    EdgeKind kind;
  };

  std::unordered_map<FileId, std::vector<SrcRef>> refs_by_file;

  for (NodeId target : targets) {
    const Node *target_node = graph.node(target);
    if (!target_node)
      continue;
    if (target_node->kind == NodeKind::File)
      continue;

    for (EdgeId eid : graph.in_edges(target)) {
      const Edge &e = graph.edges[eid];
      const Node *src = graph.node(e.src);
      if (!src)
        continue;

      // TODO filter for EdgeKind::Reference when semantic edges added in graph
      refs_by_file[src->file_id].push_back(SrcRef{
          .line = src->start_line,
          .kind = e.kind,
      });
    }
  }

  std::vector<ReferencedFile> result;
  result.reserve(refs_by_file.size());

  for (auto &[fid, refs] : refs_by_file) {
    const FileRecord *file = graph.file(fid);
    if (!file)
      continue;

    std::sort(refs.begin(), refs.end(),
              [](const SrcRef &a, const SrcRef &b) { return a.line < b.line; });

    std::vector<Reference> out_refs;
    out_refs.reserve(refs.size());

    for (auto &r : refs) {
      out_refs.push_back(Reference{
          .line = r.line,
          .kind = r.kind,
          .snippet = get_snippet(file->path, r.line, r.line, context),
      });
    }

    result.push_back(ReferencedFile{
        .file = file->path,
        .refs = std::move(out_refs),
    });
  }

  std::sort(result.begin(), result.end(),
            [](const ReferencedFile &a, const ReferencedFile &b) {
              return a.file < b.file;
            });

  return to_json(QueryResponse{
      .op = "find_refs",
      .status = true,
      .results = FindRefsResult{std::move(result)},
  });
}

nlohmann::ordered_json QueryEngine::call_graph(std::string_view symbol,
                                               int64_t context) const {
  std::vector<NodeId> seeds;

  auto exact = graph.find_exact(symbol);
  if (!exact.empty()) {
    seeds.assign(exact.begin(), exact.end());
  } else {
    auto fuzzy = graph.find_fuzzy(symbol);
    seeds.assign(fuzzy.begin(), fuzzy.end());
  }

  int64_t kMaxDepth = context == 0 ? 3 : context;

  std::unordered_map<NodeId, std::uint64_t> json_id;
  std::vector<CGNode> nodes;
  std::vector<CGEdge> edges;

  std::deque<std::pair<NodeId, int>> queue;
  std::unordered_set<NodeId> visited;

  for (NodeId seed : seeds) {
    const Node *n = graph.node(seed);
    if (!n || n->kind == NodeKind::File)
      continue;

    if (visited.insert(seed).second) {
      std::uint64_t jid = static_cast<std::uint64_t>(nodes.size());

      json_id[seed] = jid;

      const FileRecord *f = graph.file(n->file_id);

      nodes.push_back(CGNode{
          .id = jid,
          .file = f ? f->path : "",
          .line = n->start_line,
          .name = n->name,
          .qualified_name = n->qualified_name,
          .kind = n->kind,
      });

      queue.emplace_back(seed, 0);
    }
  }

  while (!queue.empty()) {
    auto [current, depth] = queue.front();
    queue.pop_front();

    if (depth >= kMaxDepth)
      continue;

    for (EdgeId eid : graph.out_edges(current)) {
      const Edge &e = graph.edges[eid];
      if (e.kind != EdgeKind::Calls)
        continue;

      const Node *callee = graph.node(e.dst);
      if (!callee)
        continue;
      if (callee->kind == NodeKind::File)
        continue;

      auto it = json_id.find(e.dst);
      if (it == json_id.end()) {
        std::uint64_t jid = static_cast<std::uint64_t>(nodes.size());

        json_id[e.dst] = jid;

        const FileRecord *f = graph.file(callee->file_id);

        nodes.push_back(CGNode{
            .id = jid,
            .file = f ? f->path : "",
            .line = callee->start_line,
            .name = callee->name,
            .qualified_name = callee->qualified_name,
            .kind = callee->kind,
        });
        it = json_id.find(e.dst);
      }

      edges.push_back(CGEdge{
          .src = json_id.at(current),
          .dst = it->second,
          .kind = e.kind,
      });

      if (visited.insert(e.dst).second) {
        queue.emplace_back(e.dst, depth + 1);
      }
    }
  }

  return to_json(QueryResponse{
      .op = "call_graph",
      .status = true,
      .results = CallGraphResult{std::move(nodes), std::move(edges)},
  });
}

nlohmann::ordered_json QueryEngine::file_context(std::string_view path) const {
  std::string normalized =
      std::filesystem::path(path).lexically_normal().generic_string();

  auto hits = graph.find_exact(normalized);

  NodeId file_node_id = kInvalidNodeId;

  for (NodeId nid : hits) {
    const Node *n = graph.node(nid);

    if (n && n->kind == NodeKind::File) {
      file_node_id = nid;
      break;
    }
  }

  if (file_node_id == kInvalidNodeId) {
    return to_json(QueryResponse{
        .op = "file_context",
        .status = true,
        .results = FileContextResult{},
    });
  }

  const FileRecord *file = graph.file(file_node_id);
  if (!file) {
    return to_json(QueryResponse{
        .op = "file_context",
        .status = true,
        .results = FileContextResult{},
    });
  }

  std::vector<FCtxNode> nodes;

  for (const Node &n : graph.nodes) {
    if (n.file_id != file->id)
      continue;
    if (n.kind == NodeKind::File)
      continue;

    nodes.push_back(FCtxNode{
        .start_line = n.start_line,
        .end_line = n.end_line,
        .name = n.name,
        .qualified_name = n.qualified_name,
        .kind = n.kind,
    });
  }

  std::sort(nodes.begin(), nodes.end(),
            [](const FCtxNode &a, const FCtxNode &b) {
              return a.start_line < b.start_line;
            });

  return to_json(QueryResponse{
      .op = "file_context",
      .status = true,
      .results = FileContextResult{std::move(nodes)},
  });
}

nlohmann::ordered_json QueryEngine::exec_query(const Query &q) const {
  if (q.op == "find_def")
    return find_def(q.symbol, q.context);

  if (q.op == "find_refs")
    return find_refs(q.symbol, q.context);

  if (q.op == "call_graph")
    return call_graph(q.symbol, q.context);

  if (q.op == "file_context")
    return file_context(q.symbol);

  return to_json(QueryResponse{.op = q.op,
                               .status = false,
                               .results = ErrorResult{"operation not found"}});
}

} // namespace qdcg::core
