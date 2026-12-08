#pragma once

#include "core/graph.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace qdcg::core {

struct IndexOptions {
  std::filesystem::path repo;
  std::filesystem::path qdcg_dir;
  std::string git_head;
};

enum class BuildStatus : std::uint8_t {
  Failed,
  Unchanged,
  Built,
  Reindexed,
  UnchangedWithWarnings,
  BuiltWithWarnings,
  ReindexedWithWarnings,
};

struct IndexWarning {
  std::string path;
  std::string message;
};

struct IndexResult {
  BuildStatus status = BuildStatus::Failed;
  std::string snapshot_filename = "";
  std::string error = "";
  std::vector<IndexWarning> warnings;
};

struct IndexUpdate {
  IndexResult result;
  Graph graph;
};

IndexUpdate build_full(const IndexOptions &opts);

IndexUpdate build_incremental(const IndexOptions &opts);

IndexResult commit_snapshot(const IndexOptions &opts, const Graph &graph,
                            const IndexResult &build_result);

} // namespace qdcg::core
