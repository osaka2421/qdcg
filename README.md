# QDCG

Queryable Directed Code Graph: implementation, agent tool interface and skill for syntax and semantic aware codebase understanding.

## Build

### Prerequisites

Required for the C++ build:

- CMake **3.25+**
- Ninja
- A C++23 compiler (GCC 13+ or Clang 16+ recommended)
- Git, for CMake `FetchContent`
- vcpkg, or equivalent system packages for:
  - protobuf
  - abseil
  - OpenSSL
  - doctest
- Network access during the first configure, to fetch:
  - nlohmann/json
  - tree-sitter
  - tree-sitter-python
  - doctest

Debug Build:

```bash
cmake -G Ninja -B build
cmake --build build
```

Release build:

```bash
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
```

The binaries are written to:

```text
build/bin/qdcg-index
build/bin/qdcg-query
```

### Run Tests

```bash
# Debug
ctest --test-dir build --output-on-failure

# Release
ctest --test-dir build-release --output-on-failure
```

## Indexing

`qdcg-index` builds and maintains snapshots under `<repo>/.qdcg/`.

```bash
# Full rebuild
./build/bin/qdcg-index build --repo /path/to/repo

# Incremental reindex
./build/bin/qdcg-index reindex --repo /path/to/repo

# Inspect the current snapshot
./build/bin/qdcg-index stats --repo /path/to/repo
```

`--repo` defaults to the current directory.

Build behavior:

- `build` performs a full rebuild and writes a snapshot.
- `reindex` diffs against the current snapshot and reuses unchanged files.
- Both commands update `.qdcg/manifest.json` and retain up to 3 snapshots.
- Snapshots are named from the repository Merkle root.

## Querying

`qdcg-query` is a one-shot query binary. It loads the current snapshot from the manifest unless `--snapshot` is provided.

```bash
# Find a definition by qualified name, then fall back to fuzzy name matching
./build/bin/qdcg-query \
  --repo /path/to/repo \
  --op find_def \
  --symbol pkg.module.function \
  --context 2

# Find incoming references/calls/imports for a symbol
./build/bin/qdcg-query \
  --repo /path/to/repo \
  --op find_refs \
  --symbol pkg.module.function \
  --context -1

# Traverse outgoing Calls edges
./build/bin/qdcg-query \
  --repo /path/to/repo \
  --op call_graph \
  --symbol pkg.module.function \
  --context 2

# List extracted nodes in a file
./build/bin/qdcg-query \
  --repo /path/to/repo \
  --op file_context \
  --symbol path/to/file.py
```

Options:

| Option            | Description                                                                                                         |
| ----------------- | ------------------------------------------------------------------------------------------------------------------- |
| `--repo PATH`     | Repository root. Defaults to `.`                                                                                    |
| `--snapshot PATH` | Use an explicit snapshot instead of resolving via the manifest                                                      |
| `--op OP`         | `find_def`, `find_refs`, `call_graph`, or `file_context`                                                            |
| `--symbol SYM`    | Symbol name, qualified name, or file path, depending on the operation                                               |
| `--context N`     | Snippet context. `-1` disables snippets, `0` includes only the matching line, positive values add surrounding lines |

Query output is JSON. Every response includes:

```json
{
  "format_version": 1,
  "op": "find_def",
  "status": true,
  "results": []
}
```

## Project layout

```text
cpp/apps/       qdcg-index and qdcg-query entrypoints
cpp/include/    public core headers
cpp/src/core/   graph, indexer, snapshot, manifest, and query engine
cpp/src/core/lang/ts/  Tree-sitter and Python extractors
cpp/tests/      doctest test suite
proto/          snapshot protobuf schema
src/qdcg/       Python-facing tooling
```

## Similar work

- [Reliable Graph-RAG for Codebases: AST-Derived Graphs vs LLM-Extracted Knowledge Graphs](https://arxiv.org/abs/2601.08773)
- [CodexGraph: Bridging Large Language Models and Code Repositories via Code Graph Databases](https://arxiv.org/abs/2408.03910)
- [RepoGraph: Enhancing AI Software Engineering with Repository-level Code Graph](https://arxiv.org/abs/2410.14684v1)
- [LocAgent: Graph-Guided LLM Agents for Code Localization](https://arxiv.org/abs/2503.09089)

---

Diploma Capstone Project by Samyak Bambole, Saransh Mhadaye, Soham Geedh and Aayush Rane.
