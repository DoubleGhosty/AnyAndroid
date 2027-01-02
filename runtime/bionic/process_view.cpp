// What /proc shows of the native side of the process (vfs/process_view.h): where its libraries and its files are mapped,
// its auxiliary vector, limits, directory and environment.
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "elf/elf_loader.h"
#include "internal.h"
#include "vfs/process_view.h"

namespace aa::bionic {

namespace {

constexpr uint64_t kPage = 4096;
uint64_t page_of(uint64_t at) { return at & ~(kPage - 1); }
uint64_t page_after(uint64_t at) { return page_of(at + kPage - 1); }

// What mmap mapped, by address. Under a lock of its own, which nothing else is taken under: mmap's is held while it
// waits for the VFS's, and /proc is read under that one.
std::mutex g_lock;
std::map<uint64_t, vfs::MappedPart>& mapped() {
  static auto* m = new std::map<uint64_t, vfs::MappedPart>();
  return *m;
}

vfs::MappedPart slice(const vfs::MappedPart& part, uint64_t begin, uint64_t end) {
  vfs::MappedPart s = part;
  s.begin = begin;
  s.end = end;
  if (part.inode) s.offset += begin - part.begin;
  return s;
}

// g_lock held.
void cut(uint64_t begin, uint64_t end) {
  auto& all = mapped();
  auto it = all.upper_bound(begin);
  if (it != all.begin()) --it;
  while (it != all.end() && it->second.begin < end) {
    const vfs::MappedPart part = it->second;
    if (part.end <= begin) {
      ++it;
      continue;
    }
    it = all.erase(it);
    if (part.begin < begin) all[part.begin] = slice(part, part.begin, begin);
    if (part.end > end) all[end] = slice(part, end, part.end);
  }
}

struct ProgramHeader {  // Elf64_Phdr
  uint32_t type, flags;
  uint64_t offset, vaddr, paddr, filesz, memsz, align;
};

// The segments of a loaded library as bionic's linker maps them: the file's pages, then what it has beyond the file.
void add_library(std::vector<vfs::MappedPart>& parts, const elf::Library& library) {
  // LibraryFile::id_of: the file, its inode, where the library starts in it (in an APK).
  const std::string& id = library.id();
  const size_t plus = id.rfind('+'), hash = id.rfind('#', plus);
  vfs::MappedPart whole;
  whole.name = library.name();
  uint64_t start = 0;
  if (plus != id.npos && hash != id.npos) {
    whole.name = id.substr(0, hash);
    whole.inode = std::strtoull(id.c_str() + hash + 1, nullptr, 10);
    start = std::strtoull(id.c_str() + plus + 1, nullptr, 10);
  }
  if (!whole.inode) whole.inode = 1;
  const auto* headers = static_cast<const ProgramHeader*>(library.phdrs());
  for (uint16_t i = 0; headers && i < library.phnum(); ++i) {
    const ProgramHeader& h = headers[i];
    if (h.type != 1 || !h.memsz) continue;  // PT_LOAD
    const uint64_t begin = library.base() + page_of(h.vaddr), file_end = library.base() + page_after(h.vaddr + h.filesz);
    const uint64_t end = library.base() + page_after(h.vaddr + h.memsz);
    vfs::MappedPart part = whole;
    part.code = library.aarch64() && (h.flags & 1);
    part.begin = begin;
    part.end = h.filesz ? file_end : begin;
    part.offset = start + page_of(h.offset);
    if (part.begin < part.end) parts.push_back(part);
    if (part.end < end) {
      vfs::MappedPart zeros;
      zeros.begin = part.end;
      zeros.end = end;
      zeros.name = "[anon:.bss]";
      parts.push_back(std::move(zeros));
    }
  }
}

// Linkers can map two segments to one page (a library aligned to less): the later one wins, as with MAP_FIXED.
void separate(std::vector<vfs::MappedPart>& parts) {
  std::stable_sort(parts.begin(), parts.end(), [](const auto& a, const auto& b) { return a.begin < b.begin; });
  for (size_t i = 0; i + 1 < parts.size(); ++i) parts[i].end = std::min(parts[i].end, parts[i + 1].begin);
  std::erase_if(parts, [](const auto& p) { return p.begin >= p.end; });
}

std::vector<vfs::MappedPart> mappings() {
  std::vector<vfs::MappedPart> parts;
  if (process().linker) {
    for (const auto& library : process().linker->libraries()) add_library(parts, *library);
  }
  separate(parts);
  const size_t libraries = parts.size();
  std::vector<vfs::MappedPart> files;
  {
    std::lock_guard<std::mutex> lock(g_lock);
    for (const auto& [begin, part] : mapped()) files.push_back(part);
  }
  // Libraries may lie in memory the application had reserved (android_dlopen_ext).
  for (const vfs::MappedPart& part : files) {
    uint64_t at = part.begin;
    for (size_t i = 0; i < libraries && at < part.end; ++i) {
      if (parts[i].end <= at || parts[i].begin >= part.end) continue;
      if (parts[i].begin > at) parts.push_back(slice(part, at, parts[i].begin));
      at = parts[i].end;
    }
    if (at < part.end) parts.push_back(slice(part, at, part.end));
  }
  // Code the application made, for the translator: known page by page.
  const elf::AArch64Translator* translator = elf::aarch64_translator();
  if (!translator || !translator->is_code) return parts;
  std::vector<vfs::MappedPart> all(parts.begin(), parts.begin() + ptrdiff_t(libraries));
  for (size_t i = libraries; i < parts.size(); ++i) {
    for (uint64_t at = parts[i].begin; at < parts[i].end;) {
      const bool code = translator->is_code(uintptr_t(at));
      uint64_t end = at + kPage;
      while (end < parts[i].end && translator->is_code(uintptr_t(end)) == code) end += kPage;
      vfs::MappedPart s = slice(parts[i], at, end);
      s.code = code;
      all.push_back(std::move(s));
      at = end;
    }
  }
  return all;
}

std::vector<std::pair<uint64_t, uint64_t>> auxiliary_vector() {
  std::vector<std::pair<uint64_t, uint64_t>> v;
  for (uint64_t type : {16, 6, 17, 8, 11, 12, 13, 14, 23, 25, 26, 31, 15}) {  // create_elf_tables' order
    const bool identity = type >= 11 && type <= 14;  // known before any native code runs
    if (const auto value = auxiliary_value(type, vfs::process_view().aarch64)) v.emplace_back(type, identity ? vfs::owner_uid() : *value);
  }
  return v;
}

}  // namespace

void note_mapping(uint64_t begin, uint64_t size, vfs::MappedPart part) {
  part.begin = begin;
  part.end = begin + size;
  std::lock_guard<std::mutex> lock(g_lock);
  cut(part.begin, part.end);
  mapped()[begin] = std::move(part);
}

void forget_mapping(uint64_t begin, uint64_t size) {
  std::lock_guard<std::mutex> lock(g_lock);
  cut(begin, begin + size);
}

void publish_process_view(std::function<std::vector<std::pair<std::string, std::string>>()> environment) {
  vfs::ProcessView& view = vfs::process_view();
  view.arguments = [] { return program_arguments(); };
  view.current_directory = [] { return current_directory(); };
  view.environment = std::move(environment);
  view.auxiliary_vector = &auxiliary_vector;
  view.mappings = &mappings;
  view.limit = &resource_limit;
  view.umask = [] { return umask_now(); };
}

}  // namespace aa::bionic
