#include "common/mapped_file.h"

#include <stdexcept>
#include <string>

#include "common/file_io.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace aa {

#ifdef _WIN32

std::shared_ptr<const MappedFile> MappedFile::open(const std::filesystem::path& path, uint64_t max_size) {
  auto fail = [&](const char* what) {
    return std::runtime_error(std::string(what) + " : " + path_utf8(path) + " (erreur " + std::to_string(GetLastError()) + ")");
  };
  std::shared_ptr<MappedFile> out(new MappedFile());
  HANDLE file = CreateFileW(path.wstring().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) throw fail("ouverture impossible");
  LARGE_INTEGER size{};
  if (!GetFileSizeEx(file, &size)) {
    auto e = fail("taille illisible");
    CloseHandle(file);
    throw e;
  }
  if (uint64_t(size.QuadPart) > max_size) {
    CloseHandle(file);
    throw std::runtime_error("fichier trop volumineux : " + path_utf8(path) + " (" + std::to_string(size.QuadPart) +
                             " octets, limite " + std::to_string(max_size) + ")");
  }
  if (size.QuadPart == 0) {  // an empty file cannot be mapped
    CloseHandle(file);
    return out;
  }
  HANDLE section = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
  if (section) out->view_ = MapViewOfFile(section, FILE_MAP_READ, 0, 0, 0);
  if (!out->view_) {
    auto e = fail("projection en mémoire impossible");
    if (section) CloseHandle(section);
    CloseHandle(file);
    throw e;
  }
  // The view keeps the section and the file open.
  CloseHandle(section);
  CloseHandle(file);
  out->bytes_ = {static_cast<const uint8_t*>(out->view_), size_t(size.QuadPart)};
  return out;
}

MappedFile::~MappedFile() {
  if (view_) UnmapViewOfFile(view_);
}

#else

std::shared_ptr<const MappedFile> MappedFile::open(const std::filesystem::path& path, uint64_t max_size) {
  std::shared_ptr<MappedFile> out(new MappedFile());
  out->content_ = read_file(path, max_size);
  out->bytes_ = out->content_;
  return out;
}

MappedFile::~MappedFile() = default;

#endif

}  // namespace aa
