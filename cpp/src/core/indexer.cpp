#include "core/indexer.hpp"
#include "core/errors.hpp"
#include "core/graph.hpp"
#include "core/lang/languages.hpp"
#include "core/manifest.hpp"
#include "core/merkle.hpp"
#include "core/snapshot.hpp"

#include "core/lang/ts/tsextractor.hpp"

#include <filesystem>
#include <openssl/evp.h>
#include <openssl/sha.h>

#include <atomic>
#include <chrono>
#include <exception>
#include <fstream>
#include <string>
#include <thread>
#include <unordered_set>

namespace qdcg::core {

namespace {

std::string sha256_file(const std::filesystem::path &path) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return "";

  std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),
                                                              EVP_MD_CTX_free);
  if (!ctx)
    return "";

  if (EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) != 1)
    return "";

  char buf[8192];
  while (in.read(buf, sizeof(buf)) || in.gcount() > 0) {
    if (EVP_DigestUpdate(ctx.get(), buf,
                         static_cast<std::size_t>(in.gcount())) != 1)
      return "";
  }

  unsigned char hash[EVP_MAX_MD_SIZE];
  unsigned int hash_len = 0;
  if (EVP_DigestFinal_ex(ctx.get(), hash, &hash_len) != 1)
    return "";

  static constexpr char hex[] = "0123456789abcdef";
  std::string out;
  out.reserve(hash_len * 2);

  for (unsigned int i = 0; i < hash_len; ++i) {
    out.push_back(hex[hash[i] >> 4]);
    out.push_back(hex[hash[i] & 0xF]);
  }

  return out;
}

std::uint64_t count_lines(const std::filesystem::path &path) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return 0;

  std::uint64_t count = 0;
  std::string line;

  while (std::getline(in, line))
    ++count;

  return count;
}

bool should_skip(const std::string &rel) {
  static constexpr std::string_view dirs[] = {
      ".qdcg/", "__pycache__/",  ".git/", ".venv/", "venv/",
      "env/",   "node_modules/", ".tox/", "build/", "dist/",
  };

  for (auto d : dirs) {
    if (rel.starts_with(d))
      return true;

    if (rel.find("/" + std::string(d)) != std::string::npos)
      return true;
  }

  return false;
}

std::vector<std::filesystem::path>
get_source_files(const std::filesystem::path &repo) {
  namespace fs = std::filesystem;

  std::vector<fs::path> files;

  for (const auto &entry : fs::recursive_directory_iterator(
           repo, fs::directory_options::skip_permission_denied)) {
    if (!entry.is_regular_file())
      continue;

    if (!lang::is_supported_file(entry.path().extension().string()))
      continue;

    auto rel = fs::relative(entry.path(), repo).generic_string();
    if (should_skip(rel))
      continue;

    files.push_back(entry.path());
  }

  std::sort(files.begin(), files.end());

  return files;
}

Graph build_graph_from_repo(const std::filesystem::path &repo,
                            std::vector<IndexWarning> &warnings) {
  namespace fs = std::filesystem;

  auto files = get_source_files(repo);

  std::vector<std::string> hashes(files.size());
  std::vector<std::uint64_t> line_counts(files.size());

  for (std::size_t i = 0; i < files.size(); ++i) {
    hashes[i] = sha256_file(files[i]);
    line_counts[i] = count_lines(files[i]);
  }

  std::vector<lang::ts::SynResult> per_file_syn(files.size());
  std::vector<std::string> per_file_errors(files.size());

  const unsigned n_threads = std::max(1u, std::thread::hardware_concurrency());
  std::atomic<std::size_t> next{0};

  auto worker = [&] {
    while (true) {
      std::size_t i = next.fetch_add(1);

      if (i >= files.size())
        break;

      auto extractor = lang::ts::make_extractor_for(repo, files[i]);

      if (!extractor)
        continue;

      try {
        per_file_syn[i] = extractor->extract_syn(files[i]);
      } catch (const std::exception &e) {
        per_file_errors[i] = e.what();
      }
    }
  };

  std::vector<std::thread> threads;
  threads.reserve(n_threads - 1);

  for (unsigned t = 1; t < n_threads; ++t)
    threads.emplace_back(worker);

  worker();

  for (auto &t : threads)
    t.join();

  Graph g;

  std::vector<FileId> file_ids(files.size());
  file_ids.reserve(files.size());

  for (std::size_t i = 0; i < files.size(); ++i) {
    const auto rel_path = fs::relative(files[i], repo).generic_string();

    const FileId fid = g.add_file({
        .path = rel_path,
        .sha256 = std::move(hashes[i]),
        .language = lang::lang_from_extension(files[i].extension().string()),
    });

    const NodeId nid = g.add_node({
        .kind = NodeKind::File,
        .name = files[i].filename().string(),
        .qualified_name = rel_path,
        .file_id = fid,
        .start_line = 1,
        .end_line = line_counts[i],
    });

    if (fid != nid)
      throw errors::invariant_violation(
          "build_graph_from_repo: file/node id drift at " + rel_path);

    file_ids[i] = fid;
  }
  for (std::size_t i = 0; i < files.size(); ++i) {
    if (!per_file_errors[i].empty()) {
      warnings.push_back({
          .path = fs::relative(files[i], repo).generic_string(),
          .message = per_file_errors[i],
      });
      continue;
    }

    const NodeId base = g.nodes.size();

    for (auto &n : per_file_syn[i].nodes) {
      n.file_id = file_ids[i];
      const NodeId nid = g.add_node(std::move(n));
      g.add_edge({.src = file_ids[i], .dst = nid, .kind = EdgeKind::Contains});
    }

    for (const auto &e : per_file_syn[i].local_edges) {
      g.add_edge({
          .src = base + e.src_local,
          .dst = base + e.dst_local,
          .kind = e.kind,
      });
    }
  }

  return g;
}

std::string now_iso8601() {
  auto now = std::chrono::floor<std::chrono::seconds>(
      std::chrono::system_clock::now());
  return std::format("{:%Y-%m-%dT%H:%M:%SZ}", now);
}

struct FileScan {
  std::string sha256;
  std::uint64_t line_count = 0;
};

FileScan scan_file(const std::filesystem::path &path) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return {"", 0};

  std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),
                                                              EVP_MD_CTX_free);
  if (!ctx)
    return {"", 0};
  if (EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) != 1)
    return {"", 0};

  FileScan result;
  char buf[8192];

  while (in.read(buf, sizeof(buf)) || in.gcount() > 0) {
    std::size_t n = static_cast<std::size_t>(in.gcount());

    if (EVP_DigestUpdate(ctx.get(), buf, n) != 1)
      return {"", 0};

    for (std::size_t i = 0; i < n; ++i) {
      if (buf[i] == '\n')
        ++result.line_count;
    }
  }

  unsigned char hash[EVP_MAX_MD_SIZE];
  unsigned int hash_len = 0;
  if (EVP_DigestFinal_ex(ctx.get(), hash, &hash_len) != 1)
    return {"", 0};

  static constexpr char hex[] = "0123456789abcdef";
  result.sha256.reserve(hash_len * 2);

  for (unsigned int i = 0; i < hash_len; ++i) {
    result.sha256.push_back(hex[hash[i] >> 4]);
    result.sha256.push_back(hex[hash[i] & 0xF]);
  }

  return result;
}

} // namespace

IndexResult build_full(const IndexOptions &opts) {
  std::error_code ec;
  std::filesystem::create_directories(opts.qdcg_dir, ec);
  if (ec)
    return {.status = BuildStatus::Failed,
            .error =
                "cannot create " + opts.qdcg_dir.string() + ": " + ec.message(),
            .warnings = {}};

  std::vector<IndexWarning> warnings;
  Graph g = build_graph_from_repo(opts.repo, warnings);
  g.build_indexes();

  std::string merkle = merkle_root(g.files);
  auto filename = snapshot_filename_from_merkle(merkle);
  auto snap_path = snapshot_path(opts.qdcg_dir, filename.string());

  auto manifest_path = opts.qdcg_dir / "manifest.json";
  Manifest manifest{manifest_path};

  if (!manifest.snapshots.empty() &&
      manifest.snapshots.front() == filename.string()) {
    manifest.git_head = opts.git_head;
    manifest.save(manifest_path);
    return {.status = warnings.empty() ? BuildStatus::Unchanged
                                       : BuildStatus::UnchangedWithWarnings,
            .snapshot_filename = filename.string(),
            .warnings = std::move(warnings)};
  }

  snapshot_save(g, snap_path);

  manifest.format_version = kFormatVersion;
  manifest.git_head = opts.git_head;
  manifest.merkle_root = merkle;
  manifest.built_at = now_iso8601();
  manifest.snapshots.insert(manifest.snapshots.begin(), filename.string());

  {
    auto it = manifest.snapshots.begin() + 1;
    while (it != manifest.snapshots.end()) {
      if (*it == filename.string()) {
        it = manifest.snapshots.erase(it);
      } else {
        ++it;
      }
    }
  }

  // maintain 3 snapshots, delete older ones
  while (manifest.snapshots.size() > 3) {
    auto stale = manifest.snapshots.back();
    manifest.snapshots.pop_back();
    std::error_code ec;
    std::filesystem::remove(snapshot_path(opts.qdcg_dir, stale), ec);
  }

  manifest.save(manifest_path);

  return {.status = warnings.empty() ? BuildStatus::Built
                                     : BuildStatus::BuiltWithWarnings,
          .snapshot_filename = filename.string(),
          .warnings = std::move(warnings)};
}

IndexResult build_incremental(const IndexOptions &opts) {
  namespace fs = std::filesystem;

  std::error_code ec;
  fs::create_directories(opts.qdcg_dir, ec);
  if (ec)
    return {.status = BuildStatus::Failed,
            .error = "cannot create " + opts.qdcg_dir.string(),
            .warnings = {}};

  auto manifest_path = opts.qdcg_dir / "manifest.json";
  Manifest manifest;
  Graph old_graph;

  if (fs::exists(manifest_path)) {
    manifest = Manifest(manifest_path);

    if (!manifest.snapshots.empty()) {
      auto old_path = snapshot_path(opts.qdcg_dir, manifest.snapshots.front());
      old_graph = snapshot_load(old_path);
    }
  }

  if (manifest.snapshots.empty()) {
    return build_full(opts);
  }

  auto disk_files = get_source_files(opts.repo);

  std::vector<FileRecord> new_records;
  std::vector<FileScan> scans(disk_files.size());
  new_records.reserve(disk_files.size());

  for (std::size_t i = 0; i < disk_files.size(); ++i) {
    scans[i] = scan_file(disk_files[i]);

    new_records.push_back({
        .path = fs::relative(disk_files[i], opts.repo).generic_string(),
        .sha256 = scans[i].sha256,
        .language =
            lang::lang_from_extension(disk_files[i].extension().string()),
    });
  }

  auto changes = diff_files(old_graph.files, new_records);
  if (changes.empty()) {
    manifest.git_head = opts.git_head;
    manifest.save(manifest_path);

    return {.status = BuildStatus::Unchanged,
            .snapshot_filename = manifest.snapshots.front(),
            .warnings = {}};
  }

  std::unordered_map<FileId, std::vector<const Node *>> nodes_by_file;

  for (const auto &n : old_graph.nodes) {
    if (n.kind != NodeKind::File) {
      nodes_by_file[n.file_id].push_back(&n);
    }
  }

  std::unordered_map<FileId, std::vector<EdgeId>> old_local_edges_by_file;

  for (EdgeId eid = 0; eid < old_graph.edges.size(); ++eid) {
    const Edge &e = old_graph.edges[eid];

    if (e.kind != EdgeKind::Contains)
      continue;

    const Node *src = old_graph.node(e.src);

    if (!src || src->kind == NodeKind::File)
      continue;

    old_local_edges_by_file[src->file_id].push_back(eid);
  }

  std::unordered_map<std::string, FileId> old_fid_by_path;

  for (const auto &f : old_graph.files) {
    old_fid_by_path[f.path] = f.id;
  }

  std::unordered_set<std::string> changed_paths;

  for (const auto &c : changes) {
    changed_paths.insert(c.path.string());
  }

  Graph new_graph;
  std::vector<FileId> file_ids(disk_files.size());

  for (std::size_t i = 0; i < disk_files.size(); ++i) {
    const auto &abs_path = disk_files[i];

    FileId fid = new_graph.add_file(new_records[i]);

    NodeId nid = new_graph.add_node({
        .kind = NodeKind::File,
        .name = abs_path.filename().string(),
        .qualified_name = fs::relative(abs_path, opts.repo).generic_string(),
        .file_id = fid,
        .start_line = 1,
        .end_line = scans[i].line_count,
    });

    if (fid != nid)
      throw errors::invariant_violation(
          "build_incremental: file/node id drift at " +
          std::filesystem::relative(abs_path).generic_string());

    file_ids[i] = fid;
  }

  std::vector<lang::ts::SynResult> per_file_syn(disk_files.size());
  std::vector<std::string> per_file_errors(disk_files.size());
  std::vector<IndexWarning> warnings;

  const unsigned n_threads = std::max(1u, std::thread::hardware_concurrency());
  std::atomic<std::size_t> next{0};

  auto worker = [&] {
    while (true) {
      std::size_t i = next.fetch_add(1);

      if (i >= disk_files.size())
        break;

      if (!changed_paths.contains(new_records[i].path))
        continue;

      auto extractor = lang::ts::make_extractor_for(opts.repo, disk_files[i]);
      if (!extractor)
        continue;

      try {
        per_file_syn[i] = extractor->extract_syn(disk_files[i]);
      } catch (const std::exception &e) {
        per_file_errors[i] = e.what();
      }
    }
  };

  std::vector<std::thread> threads;
  threads.reserve(n_threads - 1);

  for (unsigned t = 1; t < n_threads; ++t)
    threads.emplace_back(worker);

  worker();

  for (auto &t : threads)
    t.join();

  for (std::size_t i = 0; i < disk_files.size(); ++i) {
    FileId fid = file_ids[i];

    bool unchanged = !changed_paths.contains(new_records[i].path);

    if (unchanged) {
      auto old_fid_it = old_fid_by_path.find(new_records[i].path);
      if (old_fid_it == old_fid_by_path.end())
        continue;

      std::unordered_map<NodeId, NodeId> node_remap;
      node_remap.reserve(nodes_by_file[old_fid_it->second].size());

      for (const Node *old_node : nodes_by_file[old_fid_it->second]) {
        Node copy = *old_node;
        copy.file_id = fid;

        NodeId new_nid = new_graph.add_node(std::move(copy));
        node_remap.emplace(old_node->id, new_nid);
        new_graph.add_edge(
            {.src = fid, .dst = new_nid, .kind = EdgeKind::Contains});
      }

      auto old_edges_it = old_local_edges_by_file.find(old_fid_it->second);

      if (old_edges_it != old_local_edges_by_file.end()) {
        for (EdgeId eid : old_edges_it->second) {
          const Edge &e = old_graph.edges[eid];
          auto src = node_remap.find(e.src);
          auto dst = node_remap.find(e.dst);

          if (src != node_remap.end() && dst != node_remap.end()) {
            new_graph.add_edge({
                .src = src->second,
                .dst = dst->second,
                .kind = e.kind,
            });
          }
        }
      }
    } else {
      if (!per_file_errors[i].empty()) {
        warnings.push_back({
            .path = new_records[i].path,
            .message = per_file_errors[i],
        });
        continue;
      }

      const NodeId base = new_graph.nodes.size();

      for (auto &n : per_file_syn[i].nodes) {
        n.file_id = fid;
        NodeId new_nid = new_graph.add_node(std::move(n));
        new_graph.add_edge(
            {.src = fid, .dst = new_nid, .kind = EdgeKind::Contains});
      }

      for (const auto &e : per_file_syn[i].local_edges) {
        new_graph.add_edge({
            .src = base + e.src_local,
            .dst = base + e.dst_local,
            .kind = e.kind,
        });
      }
    }
  }

  new_graph.build_indexes();

  std::string merkle = merkle_root(new_graph.files);
  auto filename = snapshot_filename_from_merkle(merkle);
  auto snap_path = snapshot_path(opts.qdcg_dir, filename.string());

  if (manifest.snapshots.front() == filename.string()) {
    manifest.git_head = opts.git_head;
    manifest.save(manifest_path);
    return {.status = warnings.empty() ? BuildStatus::Unchanged
                                       : BuildStatus::UnchangedWithWarnings,
            .snapshot_filename = filename.string(),
            .warnings = std::move(warnings)};
  }

  snapshot_save(new_graph, snap_path);

  manifest.format_version = kFormatVersion;
  manifest.git_head = opts.git_head;
  manifest.merkle_root = merkle;
  manifest.built_at = now_iso8601();
  manifest.snapshots.insert(manifest.snapshots.begin(), filename.string());

  {
    auto it = manifest.snapshots.begin() + 1;

    while (it != manifest.snapshots.end()) {
      if (*it == filename.string())
        it = manifest.snapshots.erase(it);
      else
        ++it;
    }
  }

  while (manifest.snapshots.size() > 3) {
    auto stale = manifest.snapshots.back();
    manifest.snapshots.pop_back();
    std::error_code e;
    fs::remove(snapshot_path(opts.qdcg_dir, stale), e);
  }

  manifest.save(manifest_path);
  return {.status = warnings.empty() ? BuildStatus::Reindexed
                                     : BuildStatus::ReindexedWithWarnings,
          .snapshot_filename = filename.string(),
          .warnings = std::move(warnings)};
}

} // namespace qdcg::core
