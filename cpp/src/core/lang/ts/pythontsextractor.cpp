#include "core/lang/ts/pythontsextractor.hpp"
#include "core/errors.hpp"
#include "core/lang/ts/cursor.hpp"

#include <cstdint>
#include <tree_sitter/api.h>
extern "C" const TSLanguage *tree_sitter_python(void);

#include <fstream>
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

    if (pt == "function_definition")
      return false;

    if (pt == "class_definition")
      return true;

    if (pt == "module")
      return true;

    parent = ts_node_parent(parent);
  }

  return false;
}

Node make_node(TSNode span_node, TSNode name_node, NodeKind kind,
               std::string_view source, std::string_view module) {
  std::string name(node_text(name_node, source));

  std::vector<std::string> scopes;
  TSNode parent = ts_node_parent(span_node);

  while (!ts_node_is_null(parent)) {
    std::string_view pt = ts_node_type(parent);

    if (pt == "function_definition" || pt == "class_definition") {
      TSNode pn = child_by_field(parent, "name");

      if (!ts_node_is_null(pn)) {
        scopes.emplace_back(node_text(pn, source));
      }
    }

    parent = ts_node_parent(parent);
  }

  std::reverse(scopes.begin(), scopes.end());

  std::string qualified(module);

  for (const auto &s : scopes) {
    qualified += '.';
    qualified += s;
  }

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

std::vector<Node> make_variable_nodes(TSNode assign, std::string_view source,
                                      std::string_view module) {
  std::vector<Node> out;
  TSNode left = child_by_field(assign, "left");
  if (ts_node_is_null(left))
    return out;

  std::string_view lt = ts_node_type(left);

  if (lt == "identifier") {
    out.push_back(make_node(assign, left, NodeKind::Variable, source, module));
  }

  else if (lt == "pattern_list" || lt == "tuple_pattern" ||
           lt == "list_pattern") {
    std::uint32_t count = ts_node_child_count(left);

    for (std::uint32_t i = 0; i < count; ++i) {
      TSNode child = ts_node_child(left, i);

      if (ts_node_type(child) == std::string_view("identifier")) {
        out.push_back(
            make_node(assign, child, NodeKind::Variable, source, module));
      }
    }
  }

  return out;
}

} // namespace

std::string
PythonTSExtractor::module_name(const std::filesystem::path &abs_path) const {
  auto rel = std::filesystem::relative(abs_path, repo_root());
  std::string s = rel.generic_string();

  if (s.ends_with(".py"))
    s.resize(s.size() - 3);

  std::replace(s.begin(), s.end(), '/', '.');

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

  std::vector<Node> nodes;

  walk_preorder(root, [&](TSNode n) {
    if (!ts_node_is_named(n))
      return true;

    std::string_view t = ts_node_type(n);

    if (t == "class_definition") {
      auto n_name = child_by_field(n, "name");
      nodes.push_back(
          make_node(n, n_name, NodeKind::Class, source, module_name(abs_path)));
    }

    else if (t == "function_definition") {
      auto n_name = child_by_field(n, "name");
      nodes.push_back(make_node(n, n_name, function_kind(n), source,
                                module_name(abs_path)));
    }

    else if (t == "assignment") {
      if (is_class_or_module_scope(n)) {
        for (Node v : make_variable_nodes(n, source, module_name(abs_path)))
          nodes.push_back(std::move(v));
      }
    }

    return true;
  });

  ts_tree_delete(tree);
  return nodes;
}

} // namespace qdcg::core::lang::ts
