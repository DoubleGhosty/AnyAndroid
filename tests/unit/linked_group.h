#pragma once

// Libraries that the Linker maps and links together (tests/native/elf/linker.c), in both architectures: the order in
// which bionic looks for a symbol, constructors and destructors of a circle, versions, scopes, identity of a file.
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "elf/elf_loader.h"
#include "test.h"

namespace aa::test {

struct LinkedGroup {
  std::string prefix;                                               // of the file names: "libaa_" or "libaa_arm64"
  std::string stand_ins;                                            // the directory of the provider's other forms
  std::function<std::vector<uint8_t>(const std::string&)> read;     // a file of the tests' directory
  std::function<int(const elf::Library&, const char*)> call;        // an int(void) function of a library

  std::string file(const char* name) const { return prefix + "link" + name + ".so"; }

  // Turns DT_RELAENT, which is always 24, into DT_SYMBOLIC: lld leaves it no relocation to decide.
  static void make_symbolic(std::vector<uint8_t>& bytes) {
    const uint64_t from[2] = {9, 24}, to = 16;
    int changed = 0;
    for (size_t i = 0; i + 16 <= bytes.size(); i += 8) {
      if (std::memcmp(bytes.data() + i, from, 16) == 0) std::memcpy(bytes.data() + i, &to, 8), ++changed;
    }
    CHECK_EQ(changed, 1);
  }

  std::string refusal(elf::Linker& linker, const std::string& name, const elf::Linker::Options& options = {}) const {
    const size_t before = linker.libraries().size();
    std::string what = "chargée";
    try {
      linker.load(name, options);
    } catch (const elf::LoadError& e) {
      what = e.what();
      CHECK_EQ(linker.libraries().size(), before);
    }
    return what;
  }

  void check() const {
    check_circle();
    check_scopes();
    check_versions();
    check_files();
    check_namespaces();
  }

  void check_circle() const {
    static char trace[8];
    std::memset(trace, 0, sizeof trace);
    {
      elf::Linker linker(read, [](std::string_view name) -> void* { return name == "whole_trace" ? trace : nullptr; });
      elf::Library& root = linker.load(file("root"));
      CHECK_EQ(linker.libraries().size(), size_t(3));
      CHECK_EQ(linker.libraries()[0].get(), &root);
      elf::Library& left = *linker.find_loaded(file("left"));
      elf::Library& right = *linker.find_loaded(file("right"));
      // The left one first, which needs the right one, which needs the left one, already begun.
      CHECK_EQ(std::string(static_cast<const char*>(root.symbol("trace"))), std::string("RLO"));
      CHECK_EQ(call(left, "left_value"), 41);
      CHECK_EQ(call(right, "right_value"), 42);
      CHECK_EQ(call(right, "right_calls_same"), 1);
      CHECK_EQ(*static_cast<void**>(right.symbol("right_same")), left.symbol("same"));
      CHECK_EQ(call(right, "same"), 2);
      CHECK_EQ(linker.symbol(root, "same"), left.symbol("same"));
      CHECK_EQ(linker.symbol(right, "same"), right.symbol("same"));
    }
    CHECK_EQ(std::string(trace), std::string("RLOolr"));  // the destructors: users before what they need
    elf::Linker linker([&](const std::string& name) {
      std::vector<uint8_t> bytes = read(name);
      if (name == file("right")) make_symbolic(bytes);
      return bytes;
    }, nullptr);
    linker.load(file("root"));
    CHECK_EQ(call(*linker.find_loaded(file("right")), "right_calls_same"), 2);
    CHECK_EQ(call(*linker.find_loaded(file("left")), "left_value"), 41);
  }

  void check_scopes() const {
    const std::string alone = "cannot locate symbol \"root_value\" referenced by \"" + file("alone") + "\"...";
    {
      elf::Linker linker(read, nullptr);
      linker.load(file("root"), {.global = true});
      CHECK_EQ(refusal(linker, file("alone")), alone);  // RTLD_GLOBAL is for dlsym(RTLD_DEFAULT)
      for (const auto& l : linker.libraries()) CHECK(l->rtld_global() && !l->global());
      CHECK_EQ(refusal(linker, file("counter"), {.loaded_only = true}),
               "library \"" + file("counter") + "\" wasn't loaded and RTLD_NOLOAD prevented it");
      CHECK_EQ(&linker.load(file("left"), {.loaded_only = true}), linker.find_loaded(file("left")));
    }
    // The program, or a library built for it (DF_1_GLOBAL), but not their dependencies.
    for (const bool program : {true, false}) {
      elf::Linker linker(read, nullptr);
      const elf::Library& root = linker.load(file(program ? "root" : "root_global"), {.program = program});
      CHECK(root.global() && root.rtld_global());
      CHECK(!linker.find_loaded(file("left"))->global());
      CHECK_EQ(linker.find_loaded(file("left"))->rtld_global(), program);
      CHECK_EQ(call(linker.load(file("alone")), "alone_value"), 40);
    }
    // A dependency that is not there.
    elf::Linker missing([&](const std::string& name) { return name == file("right") ? std::vector<uint8_t>() : read(name); }, nullptr);
    CHECK_EQ(refusal(missing, file("root")),
             "library \"" + file("right") + "\" not found: needed by " + file("root") + " in namespace (default)");
    CHECK_EQ(refusal(missing, file("root"), {.program = true}), "library \"" + file("right") + "\" not found: needed by main executable");
  }

  void check_versions() const {
    elf::Linker linker(read, nullptr);
    CHECK_EQ(call(linker.load(file("user_old")), "user_answer"), 1);
    CHECK_EQ(call(linker.load(file("user_new")), "user_answer"), 2);
    CHECK_EQ(call(linker.load(file("user_bare")), "user_answer"), 2);  // no version asked: the default one
    CHECK_EQ(refusal(linker, file("user_next")), "cannot locate symbol \"answer\" referenced by \"" + file("user_next") + "\"...");
    const elf::Library& provider = *linker.find_loaded(file("provider"));
    CHECK_EQ(provider.symbol("answer"), provider.symbol("answer", "TWO"));
    CHECK(provider.symbol("answer", "ONE") != nullptr && provider.symbol("answer", "ONE") != provider.symbol("answer", "TWO"));
    CHECK(provider.symbol("answer", "THREE") == nullptr && provider.symbol("only_two", "ONE") == nullptr);
    CHECK(provider.symbol("only_two") != nullptr && provider.symbol("answer_one") == nullptr);
    // A provider without versions has them all.
    elf::Linker bare([&](const std::string& name) { return read(name == file("provider") ? stand_ins + "/provider_bare.so" : name); }, nullptr);
    CHECK_EQ(call(bare.load(file("user_next")), "user_answer"), 1);
  }

  // A library is its file: not its name, nor the path it is asked for with.
  void check_files() const {
    int opened = 0;
    elf::Linker linker([&](const std::string& name) -> elf::LibraryFile {
      ++opened;
      const std::string base = name.substr(name.find_last_of('/') + 1);
      const bool link = name.starts_with("/link/");
      return {read(base), link ? "/one/" + base : name.find('/') == std::string::npos ? "/one/" + base : name};
    }, nullptr);
    const elf::Library& one = linker.load("/one/" + file("counter"));
    const elf::Library& two = linker.load("/two/" + file("counter"));
    CHECK(&one != &two);
    CHECK_EQ(call(one, "add_one") * 10 + call(one, "add_one"), 12);
    CHECK_EQ(call(two, "add_one"), 1);
    CHECK_EQ(opened, 2);
    CHECK_EQ(&linker.load("/link/" + file("counter")), &one);
    CHECK_EQ(opened, 3);
    CHECK_EQ(&linker.load("/two/" + file("counter")), &two);
    CHECK_EQ(opened, 4);  // what is at a path may have changed
    CHECK_EQ(&linker.load(file("counter")), &one);  // by DT_SONAME: the first loaded
    CHECK_EQ(opened, 4);
    CHECK_EQ(linker.libraries().size(), size_t(2));
    CHECK(linker.find_loaded("/three/" + file("counter")) == nullptr);
  }

  // A namespace has libraries of its own, whatever those of another are called, and those that another shares with it.
  void check_namespaces() const {
    const auto without_provider = [&](const std::string& name) { return name == file("provider") ? std::vector<uint8_t>() : read(name); };
    elf::Linker linker(without_provider, nullptr);
    elf::Namespace& module = linker.add_namespace("com_android_test", read);
    std::vector<std::string> constructed;
    module.constructed = [&](const elf::Library& lib) { constructed.push_back(lib.soname()); };
    const elf::Library& ours = linker.load(file("counter"));
    const elf::Library& theirs = linker.load(file("counter"), {.in = &module});
    CHECK(&ours != &theirs && ours.space() == &linker.default_namespace() && theirs.space() == &module);
    CHECK_EQ(call(ours, "add_one") * 10 + call(ours, "add_one"), 12);
    CHECK_EQ(call(theirs, "add_one"), 1);
    CHECK_EQ(linker.find_loaded(file("counter")), &ours);
    CHECK_EQ(linker.find_loaded(file("counter"), &module), &theirs);

    CHECK_EQ(refusal(linker, file("user_old")),
             "library \"" + file("provider") + "\" not found: needed by " + file("user_old") + " in namespace (default)");
    linker.default_namespace().links = {{&module, {file("counter")}}};  // not this one
    CHECK(refusal(linker, file("user_old")) != "chargée");
    linker.default_namespace().links = {{&module, {file("provider")}}};
    CHECK_EQ(call(linker.load(file("user_old")), "user_answer"), 1);
    CHECK(linker.find_loaded(file("provider")) == nullptr);
    const elf::Library* provider = linker.find_loaded(file("provider"), &module);
    CHECK(provider != nullptr);
    CHECK_EQ(call(linker.load(file("user_new")), "user_answer"), 2);  // the same one, which is there
    CHECK_EQ(linker.find_loaded(file("provider"), &module), provider);
    CHECK(constructed == std::vector<std::string>({file("counter"), file("provider")}));  // once, by name or as a dependency
    // dlsym(RTLD_DEFAULT): each in its namespace.
    CHECK(linker.symbol(nullptr, false, true, "answer") == nullptr && linker.symbol(nullptr, false, true, "add_one") == ours.symbol("add_one"));
    CHECK(linker.symbol(&theirs, false, true, "add_one") == theirs.symbol("add_one"));
  }
};

}  // namespace aa::test
