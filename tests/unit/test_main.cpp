#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>

#include "common/log.h"
#include "dex-engine/runtime.h"
#include "test.h"

#ifdef _WIN32
#include <windows.h>

#include "child_program.h"
#endif

namespace aa::test {
std::vector<TestCase>& registry() {
  static std::vector<TestCase> r;
  return r;
}
}  // namespace aa::test

// Usage: aa_unit_tests [filtre]  — runs the tests whose name contains the filter.
namespace {

// The test that runs, for a process that ends inside it (exit, abort, std::terminate): without this
// its failure says nothing at all.
const char* g_running = nullptr;

void ended_early() {
  if (!g_running) return;
  std::printf("FIN DU PROCESSUS pendant %s\n", g_running);
  std::fflush(stdout);
  g_running = nullptr;
}

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
  SetConsoleOutputCP(CP_UTF8);
  if (argc > 2 && !std::strcmp(argv[1], "--as-child")) return aa::test::run_as_child(argv[2]);
#endif
  aa::log::set_level(aa::log::Level::Off);
  std::setvbuf(stdout, nullptr, _IONBF, 0);  // what failed before an abrupt end is kept
  std::atexit(ended_early);
  std::signal(SIGABRT, [](int) { ended_early(); });
  // AA_TEST_TRACE: each test's name on stderr before it runs, for an end nothing can catch.
  const bool trace = std::getenv("AA_TEST_TRACE") != nullptr;
  const char* filter = argc > 1 ? argv[1] : "";
  int passed = 0, failed = 0;
  for (const auto& t : aa::test::registry()) {
    if (*filter && !std::strstr(t.name, filter)) continue;
    g_running = t.name;
    if (trace) std::fprintf(stderr, "> %s\n", t.name);
    try {
      t.fn();
      ++passed;
    } catch (const std::exception& e) {
      ++failed;
      std::printf("ÉCHEC %s\n  %s\n", t.name, e.what());
    } catch (const aa::rt::JavaThrow&) {
      ++failed;
      std::printf("ÉCHEC %s\n  exception Java non rattrapée\n", t.name);
    } catch (...) {
      ++failed;
      std::printf("ÉCHEC %s\n  exception inconnue\n", t.name);
    }
  }
  g_running = nullptr;
  std::printf("%d test(s) réussi(s), %d échec(s)\n", passed, failed);
  return failed ? 1 : 0;
}
