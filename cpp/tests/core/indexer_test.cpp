#include "core/indexer.hpp"
#include "core/manifest.hpp"
#include "core/snapshot.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <set>

using namespace qdcg::core;

namespace {

namespace fs = std::filesystem;

fs::path make_repo(std::string_view content) {
  auto repo = fs::temp_directory_path() / "qdcg-prune-test";
  fs::remove_all(repo);
  fs::create_directories(repo);
  std::ofstream(repo / "demo.py") << content;
  return repo;
}

std::vector<fs::path> snapshot_files(const fs::path &qdcg_dir) {
  std::vector<fs::path> out;
  for (const auto &e : fs::directory_iterator(qdcg_dir)) {
    if (e.path().extension() == ".qdcg")
      out.push_back(e.path());
  }
  return out;
}

} // namespace

TEST_CASE("indexer: build_full creates one snapshot on fresh repo") {
  auto repo = make_repo("def foo():\n    pass\n");
  auto qdcg_dir = repo / ".qdcg";

  IndexOptions opts{repo, qdcg_dir, ""};
  auto r = build_full(opts);

  CHECK(r.status == BuildStatus::Built);
  CHECK_FALSE(r.snapshot_filename.empty());

  Manifest m(qdcg_dir / "manifest.json");
  CHECK(m.snapshots.size() == 1);
  CHECK(m.snapshots.front() == r.snapshot_filename);
  CHECK(m.git_head == "");
  CHECK(m.built_at.ends_with("Z"));

  CHECK(snapshot_files(qdcg_dir).size() == 1);

  fs::remove_all(repo);
}

TEST_CASE("indexer: build_full is idempotent") {
  auto repo = make_repo("def foo():\n    pass\n");
  auto qdcg_dir = repo / ".qdcg";

  IndexOptions opts{repo, qdcg_dir, ""};
  auto r1 = build_full(opts);
  REQUIRE(r1.status == BuildStatus::Built);

  auto r2 = build_full(opts);
  CHECK(r2.status == BuildStatus::Unchanged);
  CHECK(r2.snapshot_filename == r1.snapshot_filename);

  Manifest m(qdcg_dir / "manifest.json");
  CHECK(m.snapshots.size() == 1);
  CHECK(snapshot_files(qdcg_dir).size() == 1);

  fs::remove_all(repo);
}

TEST_CASE("indexer: build_full prunes to 3 snapshots") {
  auto repo = make_repo("v0\n");
  auto qdcg_dir = repo / ".qdcg";

  IndexOptions opts{repo, qdcg_dir, ""};

  std::vector<std::string> filenames;
  for (int i = 0; i < 5; ++i) {
    std::ofstream(repo / "demo.py") << "v" << i << "\n";
    auto r = build_full(opts);
    REQUIRE(r.status == BuildStatus::Built);
    filenames.push_back(r.snapshot_filename);
  }

  std::set<std::string> unique(filenames.begin(), filenames.end());
  CHECK(unique.size() == 5);

  Manifest m(qdcg_dir / "manifest.json");
  REQUIRE(m.snapshots.size() == 3);
  CHECK(m.snapshots[0] == filenames[4]);
  CHECK(m.snapshots[1] == filenames[3]);
  CHECK(m.snapshots[2] == filenames[2]);

  auto files = snapshot_files(qdcg_dir);
  CHECK(files.size() == 3);

  std::set<std::string> on_disk;
  for (const auto &f : files)
    on_disk.insert(f.filename().string());
  CHECK(on_disk.contains(filenames[2]));
  CHECK(on_disk.contains(filenames[3]));
  CHECK(on_disk.contains(filenames[4]));
  CHECK_FALSE(on_disk.contains(filenames[0]));
  CHECK_FALSE(on_disk.contains(filenames[1]));

  fs::remove_all(repo);
}

TEST_CASE("indexer: rebuilding an old snapshot promotes it to current") {
  auto repo = make_repo("v0\n");
  auto qdcg_dir = repo / ".qdcg";

  IndexOptions opts{repo, qdcg_dir, ""};

  std::vector<std::string> filenames;
  for (int i = 0; i < 3; ++i) {
    std::ofstream(repo / "demo.py") << "v" << i << "\n";
    filenames.push_back(build_full(opts).snapshot_filename);
  }

  std::ofstream(repo / "demo.py") << "v0\n";
  auto r = build_full(opts);

  CHECK(r.status == BuildStatus::Built);
  CHECK(r.snapshot_filename == filenames[0]);

  Manifest m(qdcg_dir / "manifest.json");
  CHECK(m.snapshots.size() == 3);
  CHECK(m.snapshots.front() == filenames[0]);

  CHECK(snapshot_files(qdcg_dir).size() == 3);

  fs::remove_all(repo);
}

TEST_CASE("build_incremental: only re-extracts changed files") {
  auto repo = make_repo("def a(): pass\ndef b(): pass\n");
  IndexOptions opts{repo, repo / ".qdcg", ""};

  auto r1 = build_full(opts);
  REQUIRE(r1.status != BuildStatus::Failed);

  std::ofstream(repo / "demo.py")
      << "def a(): pass\ndef b(): pass\ndef c(): pass\n";

  auto r2 = build_incremental(opts);

  CHECK(r2.status == BuildStatus::Reindexed);
  CHECK(r2.snapshot_filename != r1.snapshot_filename);

  Graph g = snapshot_load(snapshot_path(opts.qdcg_dir, r2.snapshot_filename));

  CHECK(g.find_exact("demo.a").size() == 1);
  CHECK(g.find_exact("demo.c").size() == 1);

  fs::remove_all(repo);
}

TEST_CASE("build_incremental: unchanged repo is a no-op") {
  auto repo = make_repo("def foo(): pass\n");
  IndexOptions opts{repo, repo / ".qdcg", ""};
  auto r1 = build_full(opts);

  auto r2 = build_incremental(opts);

  CHECK(r2.status == BuildStatus::Unchanged);
  CHECK(r2.snapshot_filename == r1.snapshot_filename);

  fs::remove_all(repo);
}

TEST_CASE("build_incremental: falls back to full on missing manifest") {
  auto repo = make_repo("def foo(): pass\n");
  IndexOptions opts{repo, repo / ".qdcg", ""};

  auto r = build_incremental(opts);

  CHECK(r.status == BuildStatus::Built);
  CHECK(fs::exists(repo / ".qdcg" / "manifest.json"));

  fs::remove_all(repo);
}

TEST_CASE("indexer: build_full returns warnings for syntax errors") {
  auto repo = std::filesystem::temp_directory_path() / "qdcg-full-syntax";
  std::filesystem::remove_all(repo);
  std::filesystem::create_directories(repo);

  std::ofstream(repo / "good.py") << "def good(): pass\n";
  std::ofstream(repo / "bad.py") << "def broken(:\n    pass\n";

  IndexOptions opts{repo, repo / ".qdcg", ""};

  auto r = build_full(opts);
  REQUIRE(r.status == BuildStatus::BuiltWithWarnings);
  REQUIRE(r.warnings.size() == 1);
  CHECK(r.warnings[0].path == "bad.py");
  CHECK(r.warnings[0].message.find("syntax errors") != std::string::npos);

  auto g = snapshot_load(snapshot_path(opts.qdcg_dir, r.snapshot_filename));
  CHECK(g.find_exact("good.good").size() == 1);
  CHECK(g.find_exact("bad.broken").empty());

  auto r2 = build_full(opts);
  CHECK(r2.status == BuildStatus::UnchangedWithWarnings);
  REQUIRE(r2.warnings.size() == 1);

  std::filesystem::remove_all(repo);
}

TEST_CASE("build_incremental: syntax errors skip only the changed file") {
  auto repo = std::filesystem::temp_directory_path() / "qdcg-inc-syntax";
  std::filesystem::remove_all(repo);
  std::filesystem::create_directories(repo);

  std::ofstream(repo / "a.py") << "def a(): pass\n";
  std::ofstream(repo / "b.py") << "def b(): pass\n";

  IndexOptions opts{repo, repo / ".qdcg", ""};
  REQUIRE(build_full(opts).status != BuildStatus::Failed);

  std::ofstream(repo / "a.py") << "def broken(:\n    pass\n";
  std::ofstream(repo / "b.py") << "def b2(): pass\n";

  auto r = build_incremental(opts);
  REQUIRE(r.status == BuildStatus::ReindexedWithWarnings);
  REQUIRE(r.warnings.size() == 1);
  CHECK(r.warnings[0].path == "a.py");
  CHECK(r.warnings[0].message.find("syntax errors") != std::string::npos);

  auto g = snapshot_load(snapshot_path(opts.qdcg_dir, r.snapshot_filename));
  CHECK(g.find_exact("a.a").empty());
  CHECK(g.find_exact("b.b2").size() == 1);

  std::filesystem::remove_all(repo);
}

TEST_CASE("build_incremental: multiple files don't drift IDs") {
  auto repo = std::filesystem::temp_directory_path() / "qdcg-inc-multi";
  std::filesystem::remove_all(repo);
  std::filesystem::create_directories(repo);

  std::ofstream(repo / "a.py") << "def a(): pass\n";
  std::ofstream(repo / "b.py") << "def b(): pass\n";

  IndexOptions opts{repo, repo / ".qdcg", ""};
  REQUIRE(build_full(opts).status != BuildStatus::Failed);

  std::ofstream(repo / "a.py") << "def a(): pass\ndef c(): pass\n";

  auto r = build_incremental(opts);
  CHECK(r.status != BuildStatus::Failed);

  auto g = snapshot_load(snapshot_path(opts.qdcg_dir, r.snapshot_filename));
  for (std::size_t i = 0; i < g.file_count(); ++i) {
    CHECK(g.files[i].id == i);
    CHECK(g.nodes[i].id == i);
    CHECK(g.nodes[i].kind == NodeKind::File);
  }

  std::filesystem::remove_all(repo);
}
