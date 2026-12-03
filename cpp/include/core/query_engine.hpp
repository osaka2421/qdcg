#pragma once

#include "core/graph.hpp"

#include <cstdint>
#include <nlohmann/json.hpp>

#include <string_view>

namespace qdcg::core {

struct Query {
  std::string op;
  std::string symbol;
  int64_t context = 0;
};

struct QueryEngine {

private:
  const Graph &graph;

  nlohmann::ordered_json find_def(std::string_view symbol,
                                  int64_t context) const;

  nlohmann::ordered_json find_refs(std::string_view symbol,
                                   int64_t context) const;

  nlohmann::ordered_json call_graph(std::string_view symbol,
                                    int64_t context) const;

  nlohmann::ordered_json file_context(std::string_view path) const;

public:
  explicit QueryEngine(const Graph &graph) : graph(graph) {}

  [[nodiscard]] nlohmann::ordered_json exec_query(const Query &q) const;
};

} // namespace qdcg::core
