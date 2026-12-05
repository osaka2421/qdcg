#include "core/lang/languages.hpp"

#include "core/graph.hpp"

namespace qdcg::core::lang {

Lang lang_from_extension(std::string_view ext) {
  if (ext == ".py")
    return Lang::Python;

  if (ext == ".js" || ext == ".jsx")
    return Lang::JavaScript;

  return Lang::Unspecified;
}

bool is_supported_file(std::string_view ext) {
  return lang_from_extension(ext) != Lang::Unspecified;
}

} // namespace qdcg::core::lang
