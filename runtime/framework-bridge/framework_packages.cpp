// The packages of the system image, as PackageManagerService scans them at boot
// (/system/app, /system/priv-app and those of the product and system_ext partitions): for each
// APK, its package name and its providers' authorities, read from AndroidManifest.xml only
// (central directory and one entry, read with pread through the VFS, never the whole APK).
// The host's PackageService asks for this index to find the package of a provider that is not
// the application's (ContactsProvider, CalendarProvider...) and parses that package itself.
#include <algorithm>
#include <cstring>
#include <mutex>
#include <set>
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

// The entry described by a local header at `local`, if it is AndroidManifest.xml (else empty).
std::vector<uint8_t> manifest_at(vfs::Vfs& fs, int32_t fd, uint64_t local) {
  uint8_t header[30 + 19];
  if (fs.pread(fd, header, local) != sizeof(header) || u32(header) != 0x04034b50) return {};
  uint16_t flags = u16(header + 6), method = u16(header + 8), name_len = u16(header + 26), extra_len = u16(header + 28);
  uint32_t csize = u32(header + 18), usize = u32(header + 22);
  if (name_len != 19 || std::memcmp(header + 30, "AndroidManifest.xml", 19) != 0) return {};
  if ((flags & 0x08) || usize > (8u << 20) || csize > (8u << 20)) return {};  // sizes in a data descriptor
  std::vector<uint8_t> raw(csize);
  if (fs.pread(fd, raw, local + 30 + name_len + extra_len) != raw.size()) return {};
  if (method == 0) return raw;
  if (method == 8) return apk::inflate_raw(raw, usize);
  return {};
}

// The AndroidManifest.xml of the APK open as `fd` (empty when it cannot be read). aapt writes
// it as the first entry: its local header is read first, then the central directory if not.
std::vector<uint8_t> manifest_bytes(vfs::Vfs& fs, int32_t fd) {
  if (std::vector<uint8_t> first = manifest_at(fs, fd, 0); !first.empty()) return first;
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

constexpr int64_t kSdkVersion = 37;  // Build.VERSION.SDK_INT

struct SystemPackage {
  std::string package;
  std::string apk;
  std::string authorities;  // the providers', separated by ';'
  std::string actions;      // the actions of its activities' intent filters, separated by ';'
  std::string service_actions;  // the same for its services (RegisteredServicesCache, ADR-012)
  std::string provider_actions;  // and for its content providers (the DocumentsProviders of the file picker)
  std::string shared_user;      // android:sharedUserId; "?" before it when a resource says whether the package has left it
};

// PackageManagerService's scan of the system partitions (InitAppsHelper: the app and priv-app
// directories of system, product and system_ext, then those of each APEX module, such as
// MediaProvider's), one APK per package directory.
std::vector<SystemPackage> scan_system_packages(Runtime&) {
  vfs::Vfs& fs = libcore_vfs();
  std::vector<std::string> dirs = {"/system/app",         "/system/priv-app",          "/system/product/app",
                                   "/system/product/priv-app", "/system/system_ext/app", "/system/system_ext/priv-app"};
  try {
    std::vector<std::string> modules = fs.list("/apex");
    std::sort(modules.begin(), modules.end());
    for (const std::string& m : modules) {
      if (m.find('@') != std::string::npos) continue;  // the versioned names of the same module
      dirs.push_back("/apex/" + m + "/app");
      dirs.push_back("/apex/" + m + "/priv-app");
    }
  } catch (const vfs::VfsError&) {
  }
  std::vector<SystemPackage> out;
  for (const std::string& dir : dirs) {
    std::vector<std::string> names;
    try {
      names = fs.list(dir);
    } catch (const vfs::VfsError&) {
      continue;
    }
    std::sort(names.begin(), names.end());
    for (const std::string& name : names) {
      // <name>/<name>.apk, else the directory's APK (APEX modules name them differently).
      std::string apk = dir + "/" + name + "/" + name + ".apk";
      int32_t fd = -1;
      try {
        if (!fs.exists(apk)) {
          std::vector<std::string> files = fs.list(dir + "/" + name);
          std::sort(files.begin(), files.end());
          auto it = std::find_if(files.begin(), files.end(), [](const std::string& f) {
            return f.size() > 4 && f.compare(f.size() - 4, 4, ".apk") == 0;
          });
          if (it == files.end()) continue;
          apk = dir + "/" + name + "/" + *it;
        }
        fd = fs.open(apk, vfs::kO_RDONLY, 0);
        std::vector<uint8_t> bytes = manifest_bytes(fs, fd);
        fs.close(fd);
        fd = -1;
        if (bytes.empty()) continue;
        apk::Manifest m = apk::parse_manifest(apk::parse_axml(bytes));
        SystemPackage p{m.package, apk, {}, {}, {}, {}, {}};
        // PackageParser: an android:sharedUserMaxSdkVersion below this Android's leaves the shared user.
        const int64_t max_sdk = m.shared_user_max_sdk.value_or(0);
        if (!m.shared_user_id.empty() && (max_sdk == 0 || max_sdk >= kSdkVersion)) p.shared_user = (m.shared_user_max_sdk_resource ? "?" : "") + m.shared_user_id;
        for (const apk::Component& c : m.providers) {
          if (c.authorities.empty()) continue;
          if (!p.authorities.empty()) p.authorities += ';';
          p.authorities += c.authorities;
        }
        auto actions_of = [](const std::vector<apk::Component>& components) {
          std::set<std::string> actions;
          for (const apk::Component& c : components) {
            for (const apk::IntentFilter& f : c.filters) actions.insert(f.actions.begin(), f.actions.end());
          }
          std::string joined;
          for (const std::string& a : actions) joined += (joined.empty() ? "" : ";") + a;
          return joined;
        };
        p.actions = actions_of(m.activities);
        p.service_actions = actions_of(m.services);
        p.provider_actions = actions_of(m.providers);
        out.push_back(std::move(p));
      } catch (const std::exception& e) {
        if (fd >= 0) fs.close(fd);
        log::warn("packages", "paquet système illisible : " + apk + " (" + e.what() + ")");
      }
      catch (const vfs::VfsError&) {  // not an APK (a file, a dangling entry)
        if (fd >= 0) fs.close(fd);
      }
    }
  }
  return out;
}

// The runtime resource overlays of the image (OverlayManagerService's scan of the overlay
// directories): "package\tAPK\ttarget\ttargetName\tisStatic\tpriority\tcategory" from their
// <overlay> element. An overlay directory holds APKs, or one directory per APK.
std::vector<std::string> scan_overlays() {
  static const char* kDirs[] = {"/system/overlay", "/system/product/overlay", "/system/system_ext/overlay",
                                "/system/vendor/overlay"};
  vfs::Vfs& fs = libcore_vfs();
  std::vector<std::string> out;
  for (const char* dir : kDirs) {
    std::vector<std::string> names;
    try {
      names = fs.list(dir);
    } catch (const vfs::VfsError&) {
      continue;
    }
    std::sort(names.begin(), names.end());
    for (const std::string& name : names) {
      bool file = name.size() > 4 && name.compare(name.size() - 4, 4, ".apk") == 0;
      std::string apk = std::string(dir) + "/" + name + (file ? "" : "/" + name + ".apk");
      int32_t fd = -1;
      try {
        // A directory's APK may be named otherwise (DisplayCutoutEmulationCornerOverlay.apk).
        if (!file && !fs.exists(apk)) {
          std::vector<std::string> files = fs.list(std::string(dir) + "/" + name);
          std::sort(files.begin(), files.end());
          auto it = std::find_if(files.begin(), files.end(), [](const std::string& f) {
            return f.size() > 4 && f.compare(f.size() - 4, 4, ".apk") == 0;
          });
          if (it == files.end()) continue;
          apk = std::string(dir) + "/" + name + "/" + *it;
        }
        fd = fs.open(apk, vfs::kO_RDONLY, 0);
        std::vector<uint8_t> bytes = manifest_bytes(fs, fd);
        fs.close(fd);
        fd = -1;
        if (bytes.empty()) continue;
        apk::XmlDocument doc = apk::parse_axml(bytes);
        if (!doc.root) continue;
        const apk::XmlAttribute* package = doc.root->plain_attr("package");
        for (const auto& child : doc.root->children) {
          if (child->name != "overlay") continue;
          auto text = [&](std::string_view attr) {
            const apk::XmlAttribute* a = child->android_attr(attr);
            return a ? a->display() : std::string();
          };
          const apk::XmlAttribute* is_static = child->android_attr("isStatic");
          const apk::XmlAttribute* priority = child->android_attr("priority");
          out.push_back((package ? package->display() : std::string()) + '\t' + apk + '\t' + text("targetPackage") + '\t' +
                        text("targetName") + '\t' + (is_static && is_static->as_bool(false) ? "true" : "false") + '\t' +
                        std::to_string(priority ? priority->as_int(0) : 0) + '\t' + text("category"));
        }
      } catch (const std::exception& e) {
        if (fd >= 0) fs.close(fd);
        log::warn("packages", "overlay illisible : " + apk + " (" + e.what() + ")");
      }
      catch (const vfs::VfsError&) {
        if (fd >= 0) fs.close(fd);
      }
    }
  }
  return out;
}

}  // namespace

void register_framework_packages(rt::NativeRegistry& r) {
  // OverlayConfig.createIdmap (com_android_internal_content_om_OverlayConfig.cpp, idmap2 in
  // zygote): the idmaps of the immutable overlays of framework-res (the GMS image has some).
  // AnyAndroid's resources do not apply overlays (RRO) yet: no idmap is made, the framework
  // keeps its own resources, as on an image without overlays.
  r.bind("Lcom/android/internal/content/om/OverlayConfig;", "createIdmap",
         "(Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;Z)[Ljava/lang/String;",
         [](Runtime& rt, NativeArgs&) -> uint64_t { return rt::ret_obj(rt.new_array("[Ljava/lang/String;", 0)); },
         rt::ApiStatus::kPartial, "superpositions (RRO) non appliquées : aucune idmap");
  // IncrementalManager (android_os_incremental_IncrementalManager.cpp): the v4 signature of a
  // file of incremental file system, null for any other file (incfs::getSignature fails),
  // which is every file here: ApkSignatureVerifier then reads the APK's own signing block.
  r.bind("Landroid/os/incremental/IncrementalManager;", "nativeUnsafeGetFileSignature", "(Ljava/lang/String;)[B",
         [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_obj(rt::kNull); });
  r.bind("Landroid/os/incremental/IncrementalManager;", "nativeIsIncrementalPath", "(Ljava/lang/String;)Z",
         [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_bool(false); });
  r.bind("Landroid/os/incremental/IncrementalManager;", "nativeIsIncrementalFd", "(I)Z",
         [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_bool(false); });
  r.bind("Laa/host/services/OverlayService;", "nativeOverlays", "()[Ljava/lang/String;",
         [](Runtime& rt, NativeArgs&) -> uint64_t {
           static std::mutex lock;
           static std::vector<std::string> lines;
           static bool scanned = false;
           std::lock_guard<std::mutex> guard(lock);
           if (!scanned) {
             lines = scan_overlays();
             scanned = true;
           }
           return rt::ret_obj(string_array(rt, lines));
         });
  // "package\tAPK path\tauthorities\tactivity actions\tservice actions\tshared user\tprovider actions" for each package of
  // the system image, scanned once.
  r.bind("Laa/host/services/PackageService;", "nativeSystemPackages", "()[Ljava/lang/String;",
         [](Runtime& rt, NativeArgs&) -> uint64_t {
           static std::mutex lock;
           static std::vector<std::string> lines;
           static bool scanned = false;
           {
             std::lock_guard<std::mutex> guard(lock);
             if (!scanned) {
               for (const SystemPackage& p : scan_system_packages(rt)) lines.push_back(p.package + '\t' + p.apk + '\t' + p.authorities + '\t' + p.actions + '\t' + p.service_actions + '\t' + p.shared_user + '\t' + p.provider_actions);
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
  // An uninstalled package's; false while one of its files is still open.
  r.bind("Laa/host/services/PackageDeleter;", "nativeRemovePackageData", "(Ljava/lang/String;)Z",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (a.h(0) == rt::kNull) rt.throw_npe("packageName");
           const std::string package = rt.string_utf8(a.h(0));
           bool gone = false;
           rt.run_blocking([&] { gone = libcore_vfs().remove_package_data(package); });
           return rt::ret_bool(gone);
         });
  // Those of a package with this process's uid (android:sharedUserId), the same as its own processes'.
  r.bind("Laa/host/ChildProcess;", "nativeMountSharedUserData", "(Ljava/lang/String;)Z",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (a.h(0) == rt::kNull) rt.throw_npe("packageName");
           return libcore_vfs().mount_shared_user_data(rt.string_utf8(a.h(0))) ? 1 : 0;
         });
}

}  // namespace aa::bridge
