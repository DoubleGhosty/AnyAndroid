#pragma once

// The process that tests/native/elf/ndk_dl.c expects, in both architectures: its libraries by name, and in /data the
// files counter.so, link.so (a symbolic link to it), second.so (its copy) and packed.bin (the same after a page).
#include <windows.h>

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "bionic/bionic.h"
#include "elf/elf_loader.h"
#include "test.h"
#include "vfs/vfs.h"

namespace aa::test {

inline void check_dl(const std::string& library, const std::string& counter,
                     const std::function<std::vector<uint8_t>(const std::string&)>& read,
                     const std::function<int(const elf::Library&, const char*)>& call) {
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / ("aa-dl-" + library + std::to_string(GetCurrentProcessId()));
  const std::vector<uint8_t> file = read(counter);
  CHECK(file.size() > 1000);
  std::string failed;  // the functions, with the line of the check
  for (const char* name : {"versions", "scopes", "old_scopes", "descriptors", "refusals", "reserved_memory", "shared_relro",
                           "control_flow"}) {
    std::filesystem::remove_all(dir);
    vfs::Vfs fs;
    fs.mount("/data", vfs::host_mount(dir, false));
    fs.mount("/dev", vfs::dev_mount());
    fs.write_file("/data/counter.so", file);
    fs.write_file("/data/second.so", file);
    fs.symlink("counter.so", "/data/link.so");
    std::vector<uint8_t> packed(4096);
    packed.insert(packed.end(), file.begin(), file.end());
    fs.write_file("/data/packed.bin", packed);
    elf::Linker linker([&](const std::string& n) { return n.find('/') == std::string::npos ? elf::LibraryFile(read(n)) : bionic::library_file(fs, n); },
                       [](std::string_view symbol) { return bionic::lookup(symbol); },
                       [](std::string_view n) { return bionic::is_system_library(n); });
    bionic::Process p;
    p.vfs = &fs;
    p.linker = &linker;
    bionic::attach(std::move(p));
    bionic::set_target_sdk(std::string(name) == "old_scopes" ? 22 : 0);
    if (const int line = call(linker.load(library), name)) failed += std::string(name) + " " + std::to_string(line) + " ";
    bionic::set_target_sdk(0);
    bionic::attach({});
  }
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  CHECK_EQ(failed, std::string());
}

}  // namespace aa::test
