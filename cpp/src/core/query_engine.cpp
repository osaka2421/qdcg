#include "core/query_engine.hpp"

#include "core/queries/call_graph.hpp"
#include "core/queries/common.hpp"
#include "core/queries/file_context.hpp"
#include "core/queries/find_def.hpp"
#include "core/queries/find_refs.hpp"

#include <nlohmann/json.hpp>

#include <string_view>

namespace qdcg::core {

namespace {

using QueryHandler = nlohmann::ordered_json (*)(const Graph &,
                                                const QueryRequest &);

struct QueryEntry {
  std::string_view op;
  QueryHandler handler;
};

constexpr QueryEntry kQueries[] = {
    {"find_def", &queries::find_def},
    {"find_refs", &queries::find_refs},
    {"call_graph", &queries::call_graph},
    {"file_context", &queries::file_context},
};

} // namespace

nlohmann::ordered_json QueryEngine::exec_query(const QueryRequest &q) const {
  for (const auto &entry : kQueries) {
    if (entry.op == q.op)
      return entry.handler(graph, q);
  }

  return queries::make_error_response(q.op, "operation not found");
}

} // namespace qdcg::core
