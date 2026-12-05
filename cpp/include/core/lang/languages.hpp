#pragma once

#include "core/graph.hpp"

#include <string_view>

namespace qdcg::core::lang {

// clang-format off
inline constexpr std::string_view extensions[] = {
  ".py", // Python

  ".js",  // JavaScript
  ".jsx",
};
// clang-format on

Lang lang_from_extension(std::string_view ext);

bool is_supported_file(std::string_view ext);

} // namespace qdcg::core::lang
