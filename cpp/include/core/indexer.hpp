#pragma once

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

IndexResult build_full(const IndexOptions &opts);

IndexResult build_incremental(const IndexOptions &opts);

} // namespace qdcg::core
