#pragma once

#include "core/graph.hpp"

#include "tree_sitter/api.h"

#include <filesystem>
#include <memory>

namespace qdcg::core::lang::ts {

struct LocalEdge {
  NodeId src_local;
  NodeId dst_local;
  EdgeKind kind;
};

struct RawRef {
  NodeId src_local;
  std::string target;
  EdgeKind kind;
  std::uint64_t line;
};

struct SynResult {
private:
  struct TSTreeDeleter {
    void operator()(TSTree *tree) const noexcept {
      if (tree)
        ts_tree_delete(tree);
    }
  };

public:
  std::vector<Node> nodes;
  std::vector<LocalEdge> local_edges;
  std::vector<RawRef> unresolved_refs;

  std::unique_ptr<TSTree, TSTreeDeleter> tstree;
};

struct TSExtractor {

private:
  std::filesystem::path repo_root_;

public:
  explicit TSExtractor(std::filesystem::path repo_root)
      : repo_root_(std::move(repo_root)) {}

  virtual ~TSExtractor() = default;

  virtual Lang language() const = 0;

  virtual std::string
  module_name(const std::filesystem::path &abs_path) const = 0;

  virtual SynResult extract_syn(const std::filesystem::path &abs_path) = 0;

protected:
  const std::filesystem::path &repo_root() const { return repo_root_; }
};

std::shared_ptr<TSExtractor>
make_extractor(Lang lang, const std::filesystem::path &repo_root);

std::shared_ptr<TSExtractor>
make_extractor_for(const std::filesystem::path &repo_root,
                   const std::filesystem::path &path);

} // namespace qdcg::core::lang::ts
