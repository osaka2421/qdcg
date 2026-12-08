#pragma once

#include "core/lang/ts/tsextractor.hpp"

namespace qdcg::core::lang::ts {

struct PythonTSExtractor : public TSExtractor {

public:
  using TSExtractor::TSExtractor;

  Lang language() const override { return Lang::Python; };

  std::string module_name(const std::filesystem::path &abs_path) const override;

  SynResult extract_syn(const std::filesystem::path &abs_path) override;

  SemaResult extract_sema(const Graph &graph,
                          const std::filesystem::path &abs_path,
                          const SynResult &synres) override;
};

} // namespace qdcg::core::lang::ts
