#include "core/lang/ts/pythontsextractor.hpp"
#include "core/errors.hpp"
#include "core/lang/ts/cursor.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <tree_sitter/api.h>
extern "C" const TSLanguage *tree_sitter_python(void);

#include <fstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace qdcg::core::lang::ts {

namespace {

NodeKind function_kind(TSNode fn) {
  TSNode parent = ts_node_parent(fn);

  while (!ts_node_is_null(parent)) {
    std::string_view pt = ts_node_type(parent);

    if (pt == "class_definition")
      return NodeKind::Method;

    if (pt == "function_definition")
      return NodeKind::Function;

    parent = ts_node_parent(parent);
  }

  return NodeKind::Function;
}

bool is_class_or_module_scope(TSNode n) {
  TSNode parent = ts_node_parent(n);

  while (!ts_node_is_null(parent)) {
    std::string_view pt = ts_node_type(parent);

    if (pt == "function_definition" || pt == "lambda")
      return false;

    if (pt == "class_definition")
      return true;

    if (pt == "module")
      return true;

    parent = ts_node_parent(parent);
  }

  return false;
}

std::string scope_prefix(TSNode span_node, std::string_view source,
                         std::string_view module) {
  std::vector<std::string> scopes;
  TSNode parent = ts_node_parent(span_node);

  while (!ts_node_is_null(parent)) {
    std::string_view pt = ts_node_type(parent);

    if (pt == "function_definition" || pt == "class_definition") {
      TSNode pn = child_by_field(parent, "name");

      if (!ts_node_is_null(pn))
        scopes.emplace_back(node_text(pn, source));
    }

    parent = ts_node_parent(parent);
  }

  std::reverse(scopes.begin(), scopes.end());

  std::string qualified(module);

  for (const auto &s : scopes) {
    if (!qualified.empty())
      qualified += '.';

    qualified += s;
  }

  return qualified;
}

Node make_node_with_prefix(TSNode span_node, TSNode name_node, NodeKind kind,
                           std::string_view source, std::string_view prefix) {
  std::string name(node_text(name_node, source));
  std::string qualified(prefix);

  if (!qualified.empty())
    qualified += '.';

  qualified += name;

  return Node{
      .kind = kind,
      .name = std::move(name),
      .qualified_name = std::move(qualified),
      .file_id = kInvalidNodeId,
      .start_line = node_start_line(span_node),
      .end_line = node_end_line(span_node),
  };
}

Node make_node(TSNode span_node, TSNode name_node, NodeKind kind,
               std::string_view source, std::string_view module) {
  return make_node_with_prefix(span_node, name_node, kind, source,
                               scope_prefix(span_node, source, module));
}

struct Declarations {
  std::unordered_set<std::string_view> global;
  std::unordered_set<std::string_view> nonlocal;
};

using DeclarationsCache = std::unordered_map<std::uint32_t, Declarations>;

Declarations collect_declarations(TSNode fn, std::string_view source) {
  Declarations out;
  TSNode body = child_by_field(fn, "body");

  if (ts_node_is_null(body))
    return out;

  walk_preorder(body, [&](TSNode n) {
    if (!ts_node_eq(n, body)) {
      std::string_view t = ts_node_type(n);

      if (t == "function_definition" || t == "class_definition" ||
          t == "lambda")
        return false;
    }

    std::string_view t = ts_node_type(n);

    if (t == "global_statement" || t == "nonlocal_statement") {
      auto &names = t == "global_statement" ? out.global : out.nonlocal;
      const std::uint32_t count = ts_node_child_count(n);

      for (std::uint32_t i = 0; i < count; ++i) {
        TSNode child = ts_node_child(n, i);

        if (ts_node_is_named(child))
          names.insert(node_text(child, source));
      }
    }

    return true;
  });

  return out;
}

Declarations &declarations_for(TSNode fn, std::string_view source,
                               DeclarationsCache &cache) {
  const std::uint32_t key = ts_node_start_byte(fn);
  auto [it, inserted] = cache.try_emplace(key);

  if (inserted)
    it->second = collect_declarations(fn, source);

  return it->second;
}

TSNode nearest_function(TSNode n) {
  TSNode parent = ts_node_parent(n);

  while (!ts_node_is_null(parent)) {
    std::string_view pt = ts_node_type(parent);

    if (pt == "lambda")
      return {};

    if (pt == "function_definition")
      return parent;

    parent = ts_node_parent(parent);
  }

  return {};
}

std::optional<std::string> binding_prefix(TSNode span, std::string_view name,
                                          std::string_view source,
                                          std::string_view module,
                                          DeclarationsCache &cache) {
  if (is_class_or_module_scope(span))
    return scope_prefix(span, source, module);

  TSNode fn = nearest_function(span);

  if (ts_node_is_null(fn))
    return std::nullopt;

  const auto &decl = declarations_for(fn, source, cache);

  if (decl.global.contains(name))
    return std::string(module);

  // Function-local and nonlocal bindings are not represented yet.
  return std::nullopt;
}

template <typename PrefixFn>
void append_binding_nodes(TSNode target, TSNode span, NodeKind kind,
                          std::string_view source, std::vector<Node> &out,
                          PrefixFn &prefix_for) {
  if (ts_node_is_null(target))
    return;

  std::string_view t = ts_node_type(target);

  if (t == "identifier") {
    const std::string name(node_text(target, source));

    if (auto prefix = prefix_for(target, name)) {
      out.push_back(make_node_with_prefix(span, target, kind, source, *prefix));
    }

    return;
  }

  if (t == "attribute" || t == "subscript")
    return;

  if (t == "pattern_list" || t == "tuple_pattern" || t == "list_pattern" ||
      t == "list" || t == "tuple" || t == "parenthesized_expression" ||
      t == "as_pattern_target" || t == "list_splat_pattern" ||
      t == "dictionary_splat_pattern") {
    const std::uint32_t count = ts_node_child_count(target);

    for (std::uint32_t i = 0; i < count; ++i) {
      TSNode child = ts_node_child(target, i);

      if (ts_node_is_named(child))
        append_binding_nodes(child, span, kind, source, out, prefix_for);
    }
  }
}

void append_parameter_node(TSNode param, std::string_view source,
                           std::string_view prefix, std::vector<Node> &out) {
  auto prefix_for = [&](TSNode, std::string_view) {
    return std::optional<std::string>(prefix);
  };

  std::string_view t = ts_node_type(param);

  if (t == "identifier" || t == "list_splat_pattern" ||
      t == "dictionary_splat_pattern" || t == "tuple_pattern") {
    append_binding_nodes(param, param, NodeKind::Parameter, source, out,
                         prefix_for);
    return;
  }

  if (t == "default_parameter" || t == "typed_default_parameter") {
    TSNode name = child_by_field(param, "name");

    if (!ts_node_is_null(name)) {
      append_binding_nodes(name, param, NodeKind::Parameter, source, out,
                           prefix_for);
    }

    return;
  }

  if (t == "typed_parameter") {
    const std::uint32_t count = ts_node_child_count(param);

    for (std::uint32_t i = 0; i < count; ++i) {
      TSNode child = ts_node_child(param, i);

      if (!ts_node_is_named(child))
        continue;

      std::string_view ct = ts_node_type(child);

      if (ct == "identifier" || ct == "list_splat_pattern" ||
          ct == "dictionary_splat_pattern") {
        append_binding_nodes(child, param, NodeKind::Parameter, source, out,
                             prefix_for);
        break;
      }
    }
  }
}

void append_function_parameters(TSNode fn, std::string_view source,
                                std::string_view module,
                                std::vector<Node> &out) {
  TSNode params = child_by_field(fn, "parameters");

  if (ts_node_is_null(params))
    return;

  const std::string prefix = scope_prefix(params, source, module);
  const std::uint32_t count = ts_node_child_count(params);

  for (std::uint32_t i = 0; i < count; ++i) {
    TSNode child = ts_node_child(params, i);

    if (ts_node_is_named(child))
      append_parameter_node(child, source, prefix, out);
  }
}

} // namespace

std::string
PythonTSExtractor::module_name(const std::filesystem::path &abs_path) const {
  auto rel = std::filesystem::relative(abs_path, repo_root());
  std::string s = rel.generic_string();

  if (s.ends_with(".py"))
    s.resize(s.size() - 3);

  std::replace(s.begin(), s.end(), '/', '.');

  if (s == "__init__")
    return {};

  constexpr std::string_view package_init = ".__init__";

  if (s.ends_with(package_init))
    s.resize(s.size() - package_init.size());

  return s;
}

std::vector<Node>
PythonTSExtractor::extract_syn(const std::filesystem::path &abs_path) {
  std::ifstream in(abs_path, std::ios::binary);
  if (!in)
    throw errors::extraction_error("cannot open " + abs_path.string());

  std::string source((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());

  thread_local TSParser *parser = [] {
    TSParser *p = ts_parser_new();
    ts_parser_set_language(p, tree_sitter_python());
    return p;
  }();

  TSTree *tree =
      ts_parser_parse_string(parser, nullptr, source.c_str(),
                             static_cast<std::uint32_t>(source.size()));
  if (!tree)
    throw errors::extraction_error("parse failed for " + abs_path.string());

  TSNode root = ts_tree_root_node(tree);

  if (ts_node_has_error(root)) {
    ts_tree_delete(tree);
    throw errors::extraction_error("syntax errors in " + abs_path.string());
  }

  const std::string module = module_name(abs_path);
  DeclarationsCache declarations;
  std::vector<Node> nodes;

  walk_preorder(root, [&](TSNode n) {
    if (!ts_node_is_named(n))
      return true;

    std::string_view t = ts_node_type(n);

    if (t == "class_definition") {
      auto n_name = child_by_field(n, "name");
      nodes.push_back(make_node(n, n_name, NodeKind::Class, source, module));
    }

    else if (t == "function_definition") {
      auto n_name = child_by_field(n, "name");
      nodes.push_back(make_node(n, n_name, function_kind(n), source, module));
      append_function_parameters(n, source, module, nodes);
    }

    else if (t == "assignment" || t == "augmented_assignment") {
      TSNode left = child_by_field(n, "left");
      auto prefix_for = [&](TSNode, std::string_view name) {
        return binding_prefix(n, name, source, module, declarations);
      };

      append_binding_nodes(left, n, NodeKind::Variable, source, nodes,
                           prefix_for);
    }

    else if (t == "for_statement") {
      TSNode left = child_by_field(n, "left");
      auto prefix_for = [&](TSNode, std::string_view name) {
        return binding_prefix(n, name, source, module, declarations);
      };

      append_binding_nodes(left, n, NodeKind::Variable, source, nodes,
                           prefix_for);
    }

    else if (t == "as_pattern" || t == "except_clause") {
      TSNode alias = child_by_field(n, "alias");
      auto prefix_for = [&](TSNode, std::string_view name) {
        return binding_prefix(n, name, source, module, declarations);
      };

      append_binding_nodes(alias, n, NodeKind::Variable, source, nodes,
                           prefix_for);
    }

    else if (t == "named_expression") {
      TSNode name = child_by_field(n, "name");
      auto prefix_for = [&](TSNode, std::string_view name) {
        return binding_prefix(n, name, source, module, declarations);
      };

      append_binding_nodes(name, n, NodeKind::Variable, source, nodes,
                           prefix_for);
    }

    else if (t == "type_alias_statement") {
      TSNode left = child_by_field(n, "left");
      TSNode name = find_first_of_type(left, "identifier");
      auto prefix_for = [&](TSNode, std::string_view name) {
        return binding_prefix(n, name, source, module, declarations);
      };

      append_binding_nodes(name, n, NodeKind::Variable, source, nodes,
                           prefix_for);
    }

    return true;
  });

  ts_tree_delete(tree);
  return nodes;
}

} // namespace qdcg::core::lang::ts
