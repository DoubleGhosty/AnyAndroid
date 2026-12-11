// The packages of the system image, as PackageManagerService scans them at boot
// (/system/app, /system/priv-app and those of the product and system_ext partitions): for each
// APK, its package name and its providers' authorities, read from AndroidManifest.xml only
// (central directory and one entry, read with pread through the VFS, never the whole APK).
// The host's PackageService asks for this index to find the package of a provider that is not
// the application's (ContactsProvider, CalendarProvider...) and parses that package itself.
#include <algorithm>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "apk-inspector/axml.h"
#include "apk-inspector/inflate.h"
#include "apk-inspector/manifest.h"
#include "common/log.h"
#include "framework-bridge/internal.h"
#include "vfs/vfs.h"

namespace aa::bridge {

using rt::NativeArgs;
using rt::Runtime;

namespace {

uint32_t u32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint16_t u16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }

// The AndroidManifest.xml of the APK open as `fd` (empty when it cannot be read).
std::vector<uint8_t> manifest_bytes(vfs::Vfs& fs, int32_t fd) {
  uint64_t size = fs.fstat(fd).size;
  if (size < 22) return {};
  // End of central directory: in the last 22 + 65535 bytes.
  uint64_t tail_size = std::min<uint64_t>(size, 22 + 65535);
  std::vector<uint8_t> tail(size_t(tail_size), 0);
  if (fs.pread(fd, tail, size - tail_size) != tail.size()) return {};
  const uint8_t* eocd = nullptr;
  for (size_t i = tail.size() - 22 + 1; i-- > 0;) {
    if (u32(&tail[i]) == 0x06054b50) {
      eocd = &tail[i];
      break;
    }
  }
  if (!eocd) return {};
  uint32_t cd_size = u32(eocd + 12), cd_offset = u32(eocd + 16);
  if (cd_size > (16u << 20) || uint64_t(cd_offset) + cd_size > size) return {};
  std::vector<uint8_t> cd(cd_size);
  if (fs.pread(fd, cd, cd_offset) != cd.size()) return {};
  for (size_t at = 0; at + 46 <= cd.size();) {
    if (u32(&cd[at]) != 0x02014b50) return {};
    uint16_t method = u16(&cd[at + 10]), name_len = u16(&cd[at + 28]), extra_len = u16(&cd[at + 30]),
             comment_len = u16(&cd[at + 32]);
    uint32_t csize = u32(&cd[at + 20]), usize = u32(&cd[at + 24]), local = u32(&cd[at + 42]);
    if (at + 46 + name_len > cd.size()) return {};
    std::string_view name(reinterpret_cast<const char*>(&cd[at + 46]), name_len);
    if (name == "AndroidManifest.xml") {
      if (usize > (8u << 20) || csize > (8u << 20)) return {};
      uint8_t header[30];
      if (fs.pread(fd, header, local) != sizeof(header) || u32(header) != 0x04034b50) return {};
      uint64_t data = uint64_t(local) + 30 + u16(header + 26) + u16(header + 28);
      std::vector<uint8_t> raw(csize);
      if (fs.pread(fd, raw, data) != raw.size()) return {};
      if (method == 0) return raw;
      if (method == 8) return apk::inflate_raw(raw, usize);
      return {};
    }
    at += 46 + name_len + extra_len + comment_len;
  }
  return {};
}

struct SystemPackage {
  std::string package;
  std::string apk;
  std::string authorities;  // the providers', separated by ';'
};

// PackageManagerService's scan of the system partitions (InitAppsHelper: the app and priv-app
// directories of system, product and system_ext), one APK per package directory.
std::vector<SystemPackage> scan_system_packages(Runtime&) {
  static const char* kDirs[] = {"/system/app",         "/system/priv-app",          "/system/product/app",
                                "/system/product/priv-app", "/system/system_ext/app", "/system/system_ext/priv-app"};
  vfs::Vfs& fs = libcore_vfs();
  std::vector<SystemPackage> out;
  for (const char* dir : kDirs) {
    std::vector<std::string> names;
    try {
      names = fs.list(dir);
    } catch (const vfs::VfsError&) {
      continue;
    }
    std::sort(names.begin(), names.end());
    for (const std::string& name : names) {
      std::string apk = std::string(dir) + "/" + name + "/" + name + ".apk";
      int32_t fd = -1;
      try {
        fd = fs.open(apk, vfs::kO_RDONLY, 0);
        std::vector<uint8_t> bytes = manifest_bytes(fs, fd);
        fs.close(fd);
        fd = -1;
        if (bytes.empty()) continue;
        apk::Manifest m = apk::parse_manifest(apk::parse_axml(bytes));
        SystemPackage p{m.package, apk, {}};
        for (const apk::Component& c : m.providers) {
          if (c.authorities.empty()) continue;
          if (!p.authorities.empty()) p.authorities += ';';
          p.authorities += c.authorities;
        }
        out.push_back(std::move(p));
      } catch (const std::exception& e) {
        if (fd >= 0) fs.close(fd);
        log::warn("packages", "paquet système illisible : " + apk + " (" + e.what() + ")");
      }
    }
  }
  return out;
}

}  // namespace

void register_framework_packages(rt::NativeRegistry& r) {
  // "package\tAPK path\tauthorities" for each package of the system image, scanned once.
  r.bind("Laa/host/services/PackageService;", "nativeSystemPackages", "()[Ljava/lang/String;",
         [](Runtime& rt, NativeArgs&) -> uint64_t {
           static std::mutex lock;
           static std::vector<std::string> lines;
           static bool scanned = false;
           {
             std::lock_guard<std::mutex> guard(lock);
             if (!scanned) {
               for (const SystemPackage& p : scan_system_packages(rt)) lines.push_back(p.package + '\t' + p.apk + '\t' + p.authorities);
               scanned = true;
             }
           }
           return rt::ret_obj(string_array(rt, lines));
         });
  // installd's data directories for a system package whose provider runs in this process.
  r.bind("Laa/host/services/PackageService;", "nativeMountPackageData", "(Ljava/lang/String;)Z",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (a.h(0) == rt::kNull) rt.throw_npe("packageName");
           return libcore_vfs().mount_package_data(rt.string_utf8(a.h(0))) ? 1 : 0;
         });
}

}  // namespace aa::bridge
