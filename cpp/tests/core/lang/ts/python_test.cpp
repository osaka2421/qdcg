#include "core/errors.hpp"
#include "core/graph.hpp"
#include "core/lang/ts/pythontsextractor.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>

using namespace qdcg::core;

TEST_CASE("PythonTSExtractor: hello world") {
  auto repo = std::filesystem::temp_directory_path() / "qdcg-ts-main";
  std::filesystem::remove_all(repo);
  std::filesystem::create_directories(repo);

  auto file = repo / "test.py";

  {
    std::ofstream f(file);
    f << "def main():\n"
         "    print(\"Hello, World\")\n"
         "\n"
         "\n"
         "if __name__ == \"__main__\":\n"
         "    main()\n";
  }

  lang::ts::PythonTSExtractor ex(repo);
  auto res = ex.extract_syn(file);

  std::filesystem::remove_all(repo);

  REQUIRE(res.nodes.size() == 1);
  CHECK(res.nodes[0].name == "main");
  CHECK(res.nodes[0].kind == NodeKind::Function);
  CHECK(res.nodes[0].qualified_name == "test.main");
  CHECK(res.nodes[0].start_line == 1);
  CHECK(res.nodes[0].end_line == 2);
}

TEST_CASE("PythonTSExtractor: class with method vs function") {
  auto repo = std::filesystem::temp_directory_path() / "qdcg-ts-main";
  std::filesystem::remove_all(repo);
  std::filesystem::create_directories(repo);

  auto file = repo / "test.py";

  {
    std::ofstream f(file);
    f << "class Greeter:\n"
         "    def greet(self, name):\n"
         "        return f\"Hello, {name}\"\n"
         "def greet(name):\n"
         "    return f\"Hello, {name}, from another function!\"\n";
  }

  lang::ts::PythonTSExtractor ex(repo);

  auto res = ex.extract_syn(file);

  std::filesystem::remove_all(repo);

  REQUIRE(res.nodes.size() == 6);

  CHECK(res.nodes[0].kind == NodeKind::Class);
  CHECK(res.nodes[0].qualified_name == "test.Greeter");

  CHECK(res.nodes[1].kind == NodeKind::Method);
  CHECK(res.nodes[1].qualified_name == "test.Greeter.greet");
  CHECK(res.nodes[1].start_line == 2);
  CHECK(res.nodes[1].end_line == 3);

  CHECK(res.nodes[2].kind == NodeKind::Parameter);
  CHECK(res.nodes[2].qualified_name == "test.Greeter.greet.self");

  CHECK(res.nodes[3].kind == NodeKind::Parameter);
  CHECK(res.nodes[3].qualified_name == "test.Greeter.greet.name");

  CHECK(res.nodes[4].kind == NodeKind::Function);
  CHECK(res.nodes[4].qualified_name == "test.greet");
  CHECK(res.nodes[4].start_line == 4);
  CHECK(res.nodes[4].end_line == 5);

  CHECK(res.nodes[5].kind == NodeKind::Parameter);
  CHECK(res.nodes[5].qualified_name == "test.greet.name");
}

TEST_CASE("PythonTSExtractor: function-local variables vs global variables") {
  auto repo = std::filesystem::temp_directory_path() / "qdcg-ts-main";
  std::filesystem::remove_all(repo);
  std::filesystem::create_directories(repo);

  auto file = repo / "test.py";

  {
    std::ofstream f(file);
    f << "x = 67\n"
         "def f():\n"
         "    x = 1\n"
         "    return x\n";
  }

  lang::ts::PythonTSExtractor ex(repo);

  auto res = ex.extract_syn(file);

  std::filesystem::remove_all(repo);

  CHECK(res.nodes.size() == 2);
  CHECK(res.nodes[0].kind == NodeKind::Variable);
  CHECK(res.nodes[1].kind == NodeKind::Function);
}

TEST_CASE("PythonTSExtractor: syntax error throws extraction_error") {
  auto repo = std::filesystem::temp_directory_path() / "qdcg-ts-syntax";
  std::filesystem::remove_all(repo);
  std::filesystem::create_directories(repo);

  auto file = repo / "broken.py";

  {
    std::ofstream f(file);
    f << "def broken(:\n"
         "    pass\n";
  }

  lang::ts::PythonTSExtractor ex(repo);

  CHECK_THROWS_AS(ex.extract_syn(file), errors::extraction_error);

  std::filesystem::remove_all(repo);
}

TEST_CASE("PythonTSExtractor: missing file throws extraction_error") {
  auto repo = std::filesystem::temp_directory_path() / "qdcg-ts-missing";
  std::filesystem::remove_all(repo);
  std::filesystem::create_directories(repo);

  lang::ts::PythonTSExtractor ex(repo);

  CHECK_THROWS_AS(ex.extract_syn(repo / "missing.py"),
                  errors::extraction_error);

  std::filesystem::remove_all(repo);
}

TEST_CASE("PythonTSExtractor: function parameters") {
  auto repo = std::filesystem::temp_directory_path() / "qdcg-ts-params";
  std::filesystem::remove_all(repo);
  std::filesystem::create_directories(repo);

  auto file = repo / "test.py";

  {
    std::ofstream f(file);
    f << "def f(a, b: int = 1, *args, c=2, **kwargs):\n"
         "    pass\n"
         "class C:\n"
         "    def m(self, x):\n"
         "        pass\n"
         "def g(a: int, *args: str, **kwargs: int):\n"
         "    pass\n";
  }

  lang::ts::PythonTSExtractor ex(repo);
  auto res = ex.extract_syn(file);

  std::filesystem::remove_all(repo);

  REQUIRE(res.nodes.size() == 14);

  CHECK(res.nodes[0].kind == NodeKind::Function);
  CHECK(res.nodes[0].qualified_name == "test.f");

  CHECK(res.nodes[1].kind == NodeKind::Parameter);
  CHECK(res.nodes[1].qualified_name == "test.f.a");

  CHECK(res.nodes[2].kind == NodeKind::Parameter);
  CHECK(res.nodes[2].qualified_name == "test.f.b");

  CHECK(res.nodes[3].kind == NodeKind::Parameter);
  CHECK(res.nodes[3].qualified_name == "test.f.args");

  CHECK(res.nodes[4].kind == NodeKind::Parameter);
  CHECK(res.nodes[4].qualified_name == "test.f.c");

  CHECK(res.nodes[5].kind == NodeKind::Parameter);
  CHECK(res.nodes[5].qualified_name == "test.f.kwargs");

  CHECK(res.nodes[6].kind == NodeKind::Class);
  CHECK(res.nodes[6].qualified_name == "test.C");

  CHECK(res.nodes[7].kind == NodeKind::Method);
  CHECK(res.nodes[7].qualified_name == "test.C.m");

  CHECK(res.nodes[8].kind == NodeKind::Parameter);
  CHECK(res.nodes[8].qualified_name == "test.C.m.self");

  CHECK(res.nodes[9].kind == NodeKind::Parameter);
  CHECK(res.nodes[9].qualified_name == "test.C.m.x");

  CHECK(res.nodes[10].kind == NodeKind::Function);
  CHECK(res.nodes[10].qualified_name == "test.g");

  CHECK(res.nodes[11].kind == NodeKind::Parameter);
  CHECK(res.nodes[11].qualified_name == "test.g.a");

  CHECK(res.nodes[12].kind == NodeKind::Parameter);
  CHECK(res.nodes[12].qualified_name == "test.g.args");

  CHECK(res.nodes[13].kind == NodeKind::Parameter);
  CHECK(res.nodes[13].qualified_name == "test.g.kwargs");
}

TEST_CASE("PythonTSExtractor: module and class binding forms") {
  auto repo = std::filesystem::temp_directory_path() / "qdcg-ts-bindings";
  std::filesystem::remove_all(repo);
  std::filesystem::create_directories(repo);

  auto file = repo / "test.py";

  {
    std::ofstream f(file);
    f << "class C:\n"
         "    class_var = 1\n"
         "    class_var += 2\n"
         "    for item in []:\n"
         "        pass\n"
         "    with open(\"x\") as fh:\n"
         "        pass\n"
         "    try:\n"
         "        pass\n"
         "    except Exception as exc:\n"
         "        pass\n"
         "    if (walrus := 1):\n"
         "        pass\n"
         "    type Alias = int\n"
         "aug = 1\n"
         "aug += 2\n"
         "for i, j in []:\n"
         "    pass\n"
         "with open(\"x\") as fh, open(\"y\") as (g, h):\n"
         "    pass\n"
         "try:\n"
         "    pass\n"
         "except Exception as e:\n"
         "    pass\n"
         "if (w := 1):\n"
         "    pass\n"
         "type ModAlias = list[int]\n"
         "def f():\n"
         "    local = 1\n"
         "    local += 2\n"
         "    for x in []:\n"
         "        pass\n"
         "    with open(\"x\") as y:\n"
         "        pass\n"
         "    try:\n"
         "        pass\n"
         "    except Exception as z:\n"
         "        pass\n"
         "    if (q := 1):\n"
         "        pass\n"
         "    type L = int\n";
  }

  lang::ts::PythonTSExtractor ex(repo);
  auto res = ex.extract_syn(file);

  std::filesystem::remove_all(repo);

  std::set<std::string> names;
  for (const auto &n : res.nodes)
    names.insert(n.qualified_name);

  CHECK(names.contains("test.C.class_var"));
  CHECK(names.contains("test.C.item"));
  CHECK(names.contains("test.C.fh"));
  CHECK(names.contains("test.C.exc"));
  CHECK(names.contains("test.C.walrus"));
  CHECK(names.contains("test.C.Alias"));

  CHECK(names.contains("test.aug"));
  CHECK(names.contains("test.i"));
  CHECK(names.contains("test.j"));
  CHECK(names.contains("test.fh"));
  CHECK(names.contains("test.g"));
  CHECK(names.contains("test.h"));
  CHECK(names.contains("test.e"));
  CHECK(names.contains("test.w"));
  CHECK(names.contains("test.ModAlias"));

  CHECK_FALSE(names.contains("test.f.local"));
  CHECK_FALSE(names.contains("test.f.x"));
  CHECK_FALSE(names.contains("test.f.y"));
  CHECK_FALSE(names.contains("test.f.z"));
  CHECK_FALSE(names.contains("test.f.q"));
  CHECK_FALSE(names.contains("test.f.L"));
}

TEST_CASE("PythonTSExtractor: global assignments bind to module scope") {
  auto repo = std::filesystem::temp_directory_path() / "qdcg-ts-global";
  std::filesystem::remove_all(repo);
  std::filesystem::create_directories(repo);

  auto file = repo / "test.py";

  {
    std::ofstream f(file);
    f << "g = 0\n"
         "def f():\n"
         "    global g\n"
         "    g = 1\n";
  }

  lang::ts::PythonTSExtractor ex(repo);
  auto res = ex.extract_syn(file);

  std::filesystem::remove_all(repo);

  const auto module_g =
      std::count_if(res.nodes.begin(), res.nodes.end(), [](const Node &n) {
        return n.qualified_name == "test.g" && n.kind == NodeKind::Variable;
      });

  CHECK(module_g == 2);
  CHECK_FALSE(std::ranges::any_of(
      res.nodes, [](const Node &n) { return n.qualified_name == "test.f.g"; }));
}

TEST_CASE("PythonTSExtractor: __init__.py module naming") {
  auto repo = std::filesystem::temp_directory_path() / "qdcg-ts-init";
  std::filesystem::remove_all(repo);
  std::filesystem::create_directories(repo / "pkg");

  {
    std::ofstream(repo / "pkg" / "__init__.py") << "class C:\n    pass\n";
    std::ofstream(repo / "__init__.py") << "value = 1\n";
  }

  lang::ts::PythonTSExtractor ex(repo);

  auto package_res = ex.extract_syn(repo / "pkg" / "__init__.py");
  auto root_res = ex.extract_syn(repo / "__init__.py");

  std::filesystem::remove_all(repo);

  REQUIRE(package_res.nodes.size() == 1);
  CHECK(package_res.nodes[0].qualified_name == "pkg.C");

  REQUIRE(root_res.nodes.size() == 1);
  CHECK(root_res.nodes[0].qualified_name == "value");
}

TEST_CASE("PythonTSExtractor: async decorated and nested definitions") {
  auto repo = std::filesystem::temp_directory_path() / "qdcg-ts-decorated";
  std::filesystem::remove_all(repo);
  std::filesystem::create_directories(repo);

  auto file = repo / "test.py";

  {
    std::ofstream f(file);
    f << "@decorator\n"
         "async def outer():\n"
         "    def inner(): pass\n"
         "    class Inner:\n"
         "        def method(self): pass\n";
  }

  lang::ts::PythonTSExtractor ex(repo);
  auto res = ex.extract_syn(file);

  std::filesystem::remove_all(repo);

  REQUIRE(res.nodes.size() == 5);

  CHECK(res.nodes[0].kind == NodeKind::Function);
  CHECK(res.nodes[0].qualified_name == "test.outer");

  CHECK(res.nodes[1].kind == NodeKind::Function);
  CHECK(res.nodes[1].qualified_name == "test.outer.inner");

  CHECK(res.nodes[2].kind == NodeKind::Class);
  CHECK(res.nodes[2].qualified_name == "test.outer.Inner");

  CHECK(res.nodes[3].kind == NodeKind::Method);
  CHECK(res.nodes[3].qualified_name == "test.outer.Inner.method");

  CHECK(res.nodes[4].kind == NodeKind::Parameter);
  CHECK(res.nodes[4].qualified_name == "test.outer.Inner.method.self");
}

TEST_CASE("PythonTSExtractor: local edges and unresolved refs") {
  auto repo = std::filesystem::temp_directory_path() / "qdcg-ts-syn-facts";
  std::filesystem::remove_all(repo);
  std::filesystem::create_directories(repo);

  auto file = repo / "test.py";

  {
    std::ofstream f(file);
    f << "class Base:\n"
         "    pass\n"
         "class C(Base):\n"
         "    class_var = 1\n"
         "    def m(self, x):\n"
         "        self.helper()\n"
         "        free(x)\n"
         "    def helper(self):\n"
         "        pass\n"
         "def free(x):\n"
         "    pass\n"
         "free(1)\n";
  }

  lang::ts::PythonTSExtractor ex(repo);
  auto res = ex.extract_syn(file);

  std::filesystem::remove_all(repo);

  auto index_of = [&](std::string_view qualified_name) -> NodeId {
    for (NodeId i = 0; i < res.nodes.size(); ++i) {
      if (res.nodes[i].qualified_name == qualified_name)
        return i;
    }

    return kInvalidNodeId;
  };

  auto has_local_edge = [&](std::string_view parent, std::string_view child) {
    return std::ranges::any_of(
        res.local_edges, [&](const lang::ts::LocalEdge &e) {
          return e.src_local == index_of(parent) &&
                 e.dst_local == index_of(child) && e.kind == EdgeKind::Contains;
        });
  };

  CHECK(res.local_edges.size() == 7);

  CHECK(has_local_edge("test.C", "test.C.class_var"));
  CHECK(has_local_edge("test.C", "test.C.m"));
  CHECK(has_local_edge("test.C.m", "test.C.m.self"));
  CHECK(has_local_edge("test.C.m", "test.C.m.x"));
  CHECK(has_local_edge("test.C", "test.C.helper"));
  CHECK(has_local_edge("test.C.helper", "test.C.helper.self"));
  CHECK(has_local_edge("test.free", "test.free.x"));

  CHECK_FALSE(has_local_edge("test", "test.free"));
  CHECK_FALSE(has_local_edge("test.C.m", "test.C.class_var"));

  auto has_raw_ref = [&](NodeId src, std::string_view target, EdgeKind kind,
                         std::uint64_t line) {
    return std::ranges::any_of(
        res.unresolved_refs, [&](const lang::ts::RawRef &r) {
          return r.src_local == src && r.target == target && r.kind == kind &&
                 r.line == line;
        });
  };

  CHECK(res.unresolved_refs.size() == 4);

  CHECK(has_raw_ref(index_of("test.C"), "Base", EdgeKind::Inherits, 3));
  CHECK(has_raw_ref(index_of("test.C.m"), "self.helper", EdgeKind::Calls, 6));
  CHECK(has_raw_ref(index_of("test.C.m"), "free", EdgeKind::Calls, 7));
  CHECK(has_raw_ref(kInvalidNodeId, "free", EdgeKind::Calls, 12));
}
