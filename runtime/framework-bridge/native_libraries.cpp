// The application's native libraries (G4-J6, ADR-009): Runtime.nativeLoad loads a .so of the
// process's file system with the ELF Linker (runtime/elf) on the bionic shims (runtime/bionic),
// calls its JNI_OnLoad, and the runtime binds a native method RegisterNatives left unbound to the
// .so's Java_ symbol on its first call. After ART at android-17.0.0_r1
// (runtime/jni/java_vm_ext.cc: LoadNativeLibrary, FindNativeMethod; libdexfile's MangleForJni):
// same symbol names, same JNI_OnLoad checks, same messages.
// Simplified: one namespace for the application's libraries (ART keeps one per class loader, and looks a method up
// only in its loader's libraries); a DT_NEEDED is searched in the directories of the libraries
// already loaded (the application's lib/<abi>), not among /system's libraries.
// Some libraries of the system image run as they are, each in the namespace of its module, as linkerconfig lays them out:
// the PDF engine of android.graphics.pdf, and ICU (libicu.so, which the NDK offers).

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <tuple>

#ifdef AA_HAVE_ARM64
#include "arm64/arm64.h"
#endif
#include "apk-inspector/zip_reader.h"
#include "bionic/bionic.h"
#include "common/log.h"
#include "common/text.h"
#include "dex-engine/dex_file.h"
#include "dex-engine/jni.h"
#include "elf/elf_loader.h"
#include "elf/elf_tls.h"
#include "framework-bridge/hardware_buffer.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/native_memory.h"
#include "framework-bridge/native_symbols.h"
#include "vfs/vfs.h"

namespace aa::bridge {

namespace {

std::atomic<rt::Runtime*> g_runtime{nullptr};  // of with_native_runtime
constexpr const char* kI18n = "com.android.i18n";
constexpr const char* kPlatform = "system";  // not a module: /system/lib64

// ART's SharedLibrary: the result of a library's JNI_OnLoad, kPending on `thread` until it returns.
struct OnLoad {
  enum Result { kPending, kFailed, kOkay };
  Result result = kPending;  // like `thread`, under Libraries::on_load_lock
  std::thread::id thread = std::this_thread::get_id();
};

struct Libraries {
  std::unique_ptr<elf::Linker> linker;
  std::vector<std::string> dirs;          // where DT_NEEDED names are searched
  std::vector<std::string> platform_dirs;  // then there, for an application of the image
  std::map<std::string, elf::Namespace*> modules;  // by the name of the module
  const elf::Library* icu = nullptr;  // libicuuc.so, once it runs
  std::map<std::string, OnLoad> on_load;  // by path; under the GIL, the entries never removed
  std::mutex on_load_lock;
  std::condition_variable on_load_done;
};

Libraries& libraries() {
  static Libraries l;
  return l;
}

std::string dir_of(const std::string& path) {
  size_t slash = path.rfind('/');
  return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

// A library inside a zip file ("<apk>!/lib/x86_64/libX.so"), as bionic's open_library_in_zipfile
// opens it: the entry must be stored without compression at a page-aligned offset (zipalign -p),
// otherwise it is not found. Android loads the libraries of an APK in place so (an application
// with extractNativeLibs="false", GmsCore's Chimera modules).
elf::LibraryFile library_in_zip(vfs::Vfs& v, const std::string& path) {
  const size_t bang = path.find("!/");
  const std::string zip = v.resolve(path.substr(0, bang));
  const int32_t fd = v.open(zip, vfs::kO_RDONLY, 0);
  const std::shared_ptr<vfs::OpenFile> file = v.open_file(fd);
  v.close(fd);
  const vfs::VStat st = file->stat();
  std::shared_ptr<apk::ZipArchive> archive = apk::ZipArchive::open(st.size, [file](uint64_t offset, std::span<uint8_t> out) {
    for (size_t done = 0; done < out.size();) {
      const size_t n = file->read(offset + done, out.subspan(done));
      if (!n) throw std::runtime_error("archive tronquée");
      done += n;
    }
  });
  const apk::ZipEntry* entry = archive->find(path.substr(bang + 2));
  if (!entry || entry->method != 0 || entry->data_offset % 4096 != 0) return {};
  elf::LibraryFile library;
  library.path = zip + path.substr(bang);
  library.id = elf::LibraryFile::id_of(zip, st.ino, entry->data_offset);
  library.read = [archive, entry]() -> std::vector<uint8_t> {
    try {
      return archive->read(*entry);
    } catch (const vfs::VfsError&) {
      return {};
    }
  };
  return library;
}

elf::LibraryFile library_at(const std::string& path) {
  vfs::Vfs& v = libcore_vfs();
  try {
    return path.find("!/") != std::string::npos ? library_in_zip(v, path) : bionic::library_file(v, path);
  } catch (const vfs::VfsError&) {  // absent: the next directory, then "library not found"
    return {};
  } catch (const std::exception&) {
    return {};
  }
}

// A library of an application: a path of the VFS, or a DT_NEEDED name searched in the known directories.
elf::LibraryFile open_library(const std::string& name) {
  if (name.find('/') != std::string::npos) return library_at(name);
  const Libraries& l = libraries();
  for (const std::string& d : l.dirs) {
    elf::LibraryFile file = library_at(d + "/" + name);
    if (file.read) return file;
  }
  // A public one is the system's own: when the shims have none (libvulkan.so, libbinder_ndk.so), the image's would look for
  // drivers this device does not have.
  if (public_library(name)) return {};
  for (const std::string& d : l.platform_dirs) {
    elf::LibraryFile file = library_at(d + "/" + name);
    if (file.read) return file;
  }
  return {};
}

// The namespace of a module of the system image (an APEX), or that of the platform's own libraries.
elf::Namespace& module_namespace(elf::Linker& linker, const std::string& module) {
  elf::Namespace*& space = libraries().modules[module];
  if (!space) {
    std::string name = module;
    std::replace(name.begin(), name.end(), '.', '_');
    const std::string directory = module == kPlatform ? "/system/lib64/" : "/apex/" + module + "/lib64/";
    space = &linker.add_namespace(name, [dir = directory](const std::string& library) {
      return library_at(library.find('/') == std::string::npos ? dir + library : library);
    });
    if (module != kI18n) space->links.push_back({&module_namespace(linker, kI18n), {"libicu.so"}});
  }
  return *space;
}

// What ICU's module does as the zygote starts (libicu_jni): its data registered by android_icu_init, and libcore's locale.
void start_icu(rt::Runtime& rt, const elf::Library& icu) {
  auto* init = reinterpret_cast<void(AA_SYSV*)()>(icu.symbol("_Z16android_icu_initv"));
  if (init) {
    rt.run_blocking([&] {
      elf::attach_thread();
      init();
    });
  }
  libraries().icu = &icu;
  update_native_icu_locale(rt);
}

#ifdef AA_HAVE_ARM64
// The AArch64 translator (ADR-013): libraries of lib/arm64-v8a load and run; the JNI functions
// taking a va_list, or variadic, get it converted from AAPCS64 by the signature of their jmethodID.
void install_arm64(rt::Runtime& rt) {
  arm64::install();
  rt.set_translated_calls({&arm64::is_code, &arm64::call_method});
  arm64::set_jni_signature([](uint64_t mid) -> const char* {
    const auto* m = reinterpret_cast<const rt::Method*>(uintptr_t(mid));
    return m ? m->signature.c_str() : nullptr;
  });
  const JNINativeInterface* t = rt::jni_env(rt)->functions;
  auto add = [](auto fn, auto variadic, uint8_t method_arg, uint8_t va_arg) {
    arm64::register_jni_va_function(reinterpret_cast<uintptr_t>(fn), reinterpret_cast<uintptr_t>(variadic), method_arg, va_arg);
  };
#define AA_ARM64_JNI_V(Name)                                                        \
  add(t->Call##Name##MethodV, t->Call##Name##Method, 2, 3);                         \
  add(t->CallNonvirtual##Name##MethodV, t->CallNonvirtual##Name##Method, 3, 4);     \
  add(t->CallStatic##Name##MethodV, t->CallStatic##Name##Method, 2, 3);
  AA_ARM64_JNI_V(Object) AA_ARM64_JNI_V(Boolean) AA_ARM64_JNI_V(Byte) AA_ARM64_JNI_V(Char) AA_ARM64_JNI_V(Short)
  AA_ARM64_JNI_V(Int) AA_ARM64_JNI_V(Long) AA_ARM64_JNI_V(Float) AA_ARM64_JNI_V(Double) AA_ARM64_JNI_V(Void)
#undef AA_ARM64_JNI_V
  add(t->NewObjectV, t->NewObject, 2, 3);
}
#endif

elf::Linker& linker(rt::Runtime& rt) {
  Libraries& l = libraries();
  if (!l.linker) {
#ifdef AA_HAVE_ARM64
    install_arm64(rt);
#endif
    l.linker = std::make_unique<elf::Linker>(&open_library, [](std::string_view sym) { return bionic::lookup(sym); },
                                             [](std::string_view name) { return bionic::is_system_library(name); });
    elf::Namespace& i18n = module_namespace(*l.linker, kI18n);
    i18n.constructed = [&rt](const elf::Library& lib) {
      if (lib.soname() == "libicuuc.so") start_icu(rt, lib);
    };
    l.linker->default_namespace().links.push_back({&i18n, {"libicu.so"}});
    bionic::Process p;
    p.vfs = &libcore_vfs();
    attach_device(p);
    p.environment = process_environment();
    // ALooper (libandroid): a ready descriptor's callback runs on its Looper's thread, from
    // nativePollOnce, without the GIL and with the thread's ELF area, as a native method runs.
    p.current_looper = [] { return intptr_t(current_message_queue()); };
    p.post_to_looper = [&rt](intptr_t queue, int64_t due, std::function<void()> work) {
      rt::Runtime::Scope scope(rt, "ALooper");
      try {
        post_queue_callback(rt, int64_t(queue), due, [work = std::move(work)](rt::Runtime& r) {
          r.run_blocking([&] {
            elf::attach_thread();
            work();
          });
        });
        return true;
      } catch (...) {  // the queue was destroyed (IllegalStateException)
        return false;
      }
    };
    p.vsync_period = kVsyncPeriod;
    p.unix_sockets = unix_socket_hooks(rt);  // AF_UNIX: the libcore's sockets (libcore_net.cpp)
    p.new_fifo = &new_fifo_identity;
    p.open_fifo = [&rt](const std::string& path, int flags) {
      try {
        rt::NativeAccess access(rt);
        return int(open_path(rt, path, flags, 0));
      } catch (const vfs::VfsError& e) {
        return -int(e.err);
      } catch (...) {  // the runtime is shutting down (Process::locked, below)
        return -int(vfs::kEIO);
      }
    };
    std::tie(p.bitmap, p.unlock_bitmap) = bitmap_hooks(rt);  // libjnigraphics (framework_images.cpp)
    p.compress_image = compress_native_image;
    p.image_decoder = open_native_image;
    // libEGL, libGLESv2, ANativeWindow (gles_native.cpp); the rest of libandroid
    // (framework_native_activity.cpp).
    attach_native_graphics(rt);
    attach_native_activities(rt);
    g_runtime = &rt;  // for the rest of libandroid (native_symbols.h)
    p.symbols = &platform_symbol;
    p.linker = l.linker.get();
    // The GIL guards the VFS and the Linker; native code runs without it (invoke_jni). No C++
    // exception may cross the native frames that called the shim, as for a JNI function
    // (jni.cpp, guarded): one that ends `work` (ThreadKill while the runtime shuts down, from a
    // wait of the VFS) leaves the call unfinished, which the shim reports as a failure (on_vfs:
    // EIO); the thread ends once its native code returns to Java.
    p.locked = [&rt](const std::function<void()>& work) {
      try {
        rt::NativeAccess access(rt);
        work();
      } catch (...) {
      }
    };
    bionic::attach(std::move(p));
  }
  return *l.linker;
}

// libdexfile's MangleForJni.
std::string mangle(std::string_view s) {
  std::string out;
  std::u16string units = text::utf8_to_utf16(s);
  for (char16_t ch : units) {
    if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) {
      out += char(ch);
    } else if (ch == '.' || ch == '/') {
      out += "_";
    } else if (ch == '_') {
      out += "_1";
    } else if (ch == ';') {
      out += "_2";
    } else if (ch == '[') {
      out += "_3";
    } else {
      char buf[8];
      std::snprintf(buf, sizeof(buf), "_0%04x", unsigned(ch));
      out += buf;
    }
  }
  return out;
}

// ART's PrettyMethod: "java.lang.String com.example.Foo.bar(int, java.lang.String)".
std::string pretty(const rt::Method* m) {
  std::vector<std::string> params;
  std::string ret;
  dex::split_signature(m->signature, params, ret);
  std::string s = text::descriptor_to_java(ret) + " " + text::descriptor_to_java(m->owner->descriptor) + "." + m->name + "(";
  for (size_t i = 0; i < params.size(); ++i) s += (i ? ", " : "") + text::descriptor_to_java(params[i]);
  return s + ")";
}

void* find_native_method(rt::Runtime&, rt::Method* m, std::string& detail) {
  const std::string& d = m->owner->descriptor;
  std::string short_name = "Java_" + mangle(std::string_view(d).substr(1, d.size() - 2)) + "_" + mangle(m->name);
  std::string params = m->signature.substr(1, m->signature.find(')') - 1);
  std::string long_name = short_name + "__" + mangle(params);
  Libraries& l = libraries();
  if (l.linker) {
    // A class of the platform has its natives in the platform's libraries, an application's in its own.
    const elf::Namespace* own = &l.linker->default_namespace();
    for (const auto& lib : l.linker->libraries()) {
      if ((lib->space() == own) == m->owner->boot) continue;
      if (void* p = lib->symbol(short_name)) return p;
      if (void* p = lib->symbol(long_name)) return p;
    }
  }
  detail = "No implementation found for " + pretty(m) + " (tried " + short_name + " and " + long_name +
           ") - is the library loaded, e.g. System.loadLibrary?";
  return nullptr;
}

// The library at `path` loaded, its directory searched for its dependencies from then on, or in the namespace of
// `module`; throws with dlerror's message.
elf::Library& load_library(rt::Runtime& rt, const std::string& path, const std::string& module = {}) {
  static bool resolver_set = false;
  if (!resolver_set) {
    rt.set_native_method_resolver(&find_native_method);
    rt.set_native_thread_hook(&elf::attach_thread);
    resolver_set = true;
  }
  Libraries& l = libraries();
  std::string dir = dir_of(path);
  bool added_dir = false;
  if (module.empty() && !dir.empty() && std::find(l.dirs.begin(), l.dirs.end(), dir) == l.dirs.end() &&
      std::find(l.platform_dirs.begin(), l.platform_dirs.end(), dir) == l.platform_dirs.end()) {
    l.dirs.push_back(dir);
    added_dir = true;
  }
  try {
    elf::Linker& namespaces = linker(rt);
    elf::Linker::Options options;
    if (!module.empty()) options.in = &module_namespace(namespaces, module);
    elf::Library& lib = namespaces.load(path, options);
    allow_host_addresses(true);  // its functions may return pointers to its memory
    log::debug("jni", "bibliothèque native chargée : " + path);
    return lib;
  } catch (const std::exception&) {
    if (added_dir) l.dirs.pop_back();
    throw;
  }
}

// CheckOnLoadResult: a thread that loads a library whose JNI_OnLoad runs on another one waits for
// its end; the thread that runs it goes on (JNI_OnLoad may load its own library).
bool on_load_succeeded(rt::Runtime& rt, const OnLoad& state) {
  bool okay = false;
  rt.run_blocking([&] {
    Libraries& l = libraries();
    std::unique_lock<std::mutex> lock(l.on_load_lock);
    if (state.thread == std::this_thread::get_id()) {
      okay = true;
      return;
    }
    l.on_load_done.wait(lock, [&] { return state.result != OnLoad::kPending; });
    okay = state.result == OnLoad::kOkay;
  });
  return okay;
}

}  // namespace

void attach_native_libraries(rt::Runtime& rt) { linker(rt); }

bool with_native_runtime(const std::function<void(rt::Runtime&)>& work) {
  rt::Runtime* rt = g_runtime;
  if (!rt) return false;
  try {
    rt::NativeAccess access(*rt);
    work(*rt);
    return true;
  } catch (...) {
    return false;
  }
}

void* platform_symbol(std::string_view name) {
  for (auto* library : {&graphics_symbol, &hardware_buffer_symbol, &surface_texture_symbol, &activity_symbol,
                        &media_symbol, &image_reader_symbol, &camera_symbol, &opensles_symbol, &aaudio_symbol, &font_symbol,
                        &family_symbol, &service_symbol, &sensor_symbol, &surface_control_symbol, &helper_symbol}) {
    if (void* symbol = library(name)) return symbol;
  }
  return nullptr;
}

void* native_library_symbol(rt::Runtime& rt, const std::string& path, const std::string& symbol, std::string& error) {
  try {
    if (void* fn = load_library(rt, path).symbol(symbol)) return fn;
    error = "undefined symbol: " + symbol;
  } catch (const std::exception& e) {
    error = std::string("dlopen failed: ") + e.what();
  }
  return nullptr;
}

void update_native_icu_locale(rt::Runtime& rt) {
  const elf::Library* icu = libraries().icu;
  if (!icu) return;
  void* set = nullptr;  // uloc_setDefault_78: the version of ICU is in its names
  for (int version = 70; version < 120 && !set; ++version) set = icu->symbol("uloc_setDefault_" + std::to_string(version));
  if (!set) return;
  rt.run_blocking([&, locale = icu_default_locale()] {
    elf::attach_thread();
    int32_t error = 0;
    reinterpret_cast<void(AA_SYSV*)(const char*, int32_t*)>(set)(locale.c_str(), &error);
  });
}

void* image_symbol(rt::Runtime& rt, const std::string& library, const std::string& symbol) {
  const std::string path = "/system/lib64/" + library;
  const Libraries& l = libraries();
  const auto platform = l.modules.find(kPlatform);
  const elf::Library* lib = platform != l.modules.end() ? l.linker->find_loaded(path, platform->second) : nullptr;
  try {
    if (!lib && library_at(path).read) lib = &load_library(rt, path, kPlatform);
  } catch (const std::exception& e) {
    log::error("jni", "bibliothèque de l'image système non chargée : " + std::string(e.what()));
  }
  return lib ? lib->symbol(symbol) : nullptr;
}

void open_library_namespace(const std::string& search, const std::string& permitted) {
  // LoadedApk.makePaths and createOrUpdateClassLoaderLocked: an application of the image may use what the system's
  // directories have, which its paths then name.
  std::vector<std::string>& dirs = libraries().platform_dirs;
  for (size_t from = 0; from <= search.size();) {
    const size_t to = std::min(search.find(':', from), search.size());
    const std::string dir = search.substr(from, to - from);
    from = to + 1;
    if (dir.ends_with("/lib64") && (":" + permitted + ":").find(":" + dir + ":") != std::string::npos &&
        std::find(dirs.begin(), dirs.end(), dir) == dirs.end()) {
      dirs.push_back(dir);
    }
  }
}

std::string load_platform_library(rt::Runtime& rt, const std::string& name, bool application) {
  // Those whose natives are not the bridge's, and their module.
  static const std::map<std::string, std::string> as_they_are{{"libpdfclient.so", "com.android.mediaprovider"}};
  const std::string file = name.substr(name.rfind('/') + 1);
  const auto library = as_they_are.find(file);
  if (library == as_they_are.end()) {
    // That of an application of the image (PrintSpooler, Camera2, Gallery2...), which AOSP installs with the system's.
    const std::vector<std::string>& dirs = libraries().platform_dirs;
    const bool own = application && std::find(dirs.begin(), dirs.end(), dir_of(name)) != dirs.end() && !public_library(file);
    return own && library_at(name).read ? load_native_library(rt, name) : std::string();
  }
  const std::string path = "/apex/" + library->second + "/lib64/" + library->first;
  if (!library_at(path).read) return {};  // no system image: as before, its natives are missing
  return load_native_library(rt, path, library->second);
}

std::string load_native_library(rt::Runtime& rt, const std::string& path, const std::string& module) {
  Libraries& l = libraries();
  if (auto it = l.on_load.find(path); it != l.on_load.end()) {
    return on_load_succeeded(rt, it->second) ? std::string()
                                             : "JNI_OnLoad failed on a previous attempt to load \"" + path + "\"";
  }
  elf::Library* lib = nullptr;
  try {
    lib = &load_library(rt, path, module);
  } catch (const std::exception& e) {
    return std::string("dlopen failed: ") + e.what();
  }
  // An initializer that waits gives the GIL back: another thread may have come first.
  const auto [entry, created] = l.on_load.try_emplace(path);
  OnLoad& state = entry->second;
  if (!created) {
    return on_load_succeeded(rt, state) ? std::string() : "JNI_OnLoad failed on a previous attempt to load \"" + path + "\"";
  }
  bool ok = true;
  std::string error;
  if (void* sym = lib->symbol("JNI_OnLoad")) {
    elf::attach_thread();
    const jint version = rt::call_on_load(rt, sym);
    if (version == JNI_ERR) {
      ok = false;
      error = "JNI_ERR returned from JNI_OnLoad in \"" + path + "\"";
    } else if (version != JNI_VERSION_1_2 && version != JNI_VERSION_1_4 && version != JNI_VERSION_1_6) {
      ok = false;
      error = "Bad JNI version returned from JNI_OnLoad in \"" + path + "\": " + std::to_string(version);
    }
  }
  {
    std::lock_guard<std::mutex> guard(l.on_load_lock);
    state.result = ok ? OnLoad::kOkay : OnLoad::kFailed;
    state.thread = {};
  }
  l.on_load_done.notify_all();
  // JVM_NativeLoad: the UnsatisfiedLinkError replaces what a refused JNI_OnLoad had pending.
  JNIEnv* env = rt::jni_env(rt);
  if (!ok) env->functions->ExceptionClear(env);
  rt::throw_pending(rt);
  return error;
}

}  // namespace aa::bridge
