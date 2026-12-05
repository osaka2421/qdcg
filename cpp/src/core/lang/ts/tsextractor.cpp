#include "core/lang/ts/tsextractor.hpp"
#include "core/graph.hpp"

#include "core/lang/languages.hpp"
#include "core/lang/ts/pythontsextractor.hpp"

#include <memory>
#include <mutex>

namespace qdcg::core::lang::ts {

std::shared_ptr<TSExtractor>
make_extractor(Lang lang, const std::filesystem::path &repo_root) {
  static std::mutex mutex;
  static std::unordered_map<Lang, std::shared_ptr<TSExtractor>> extractors;

  std::lock_guard lock(mutex);

  if (auto it = extractors.find(lang); it != extractors.end())
    return it->second;

  std::shared_ptr<TSExtractor> extractor;

  switch (lang) {
  case Lang::Unspecified:
    return nullptr;

  case Lang::Python:
    extractor = std::make_shared<PythonTSExtractor>(repo_root);
    break;

    // TODO other language TSExtractors
  case Lang::JavaScript:

  default:
    return nullptr;
  }

  extractors.emplace(lang, extractor);
  return extractor;
}

std::shared_ptr<TSExtractor>
make_extractor_for(const std::filesystem::path &repo_root,
                   const std::filesystem::path &path) {
  return make_extractor(lang_from_extension(path.extension().string()),
                        repo_root);
}

} // namespace qdcg::core::lang::ts
