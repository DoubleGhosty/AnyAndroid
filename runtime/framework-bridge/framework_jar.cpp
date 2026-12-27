// android.util.jar.StrictJarFile (android_util_jar_StrictJarFile.cpp): the archive that
// ApkSignatureVerifier reads to verify a v1 signature (META-INF/*.SF), over our ZIP reader in place
// of libziparchive. Java reads the entries themselves, at the offsets given here.
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "apk-inspector/zip_reader.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/internal.h"

namespace aa::bridge {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

namespace {

using JarFile = apk::ZipArchive;

struct JarIteration {
  std::shared_ptr<JarFile> jar;
  std::string prefix;
  std::mutex lock;
  size_t next = 0;
};

// Kind tags: unique across the runtime (tests/check_handle_kinds.cmake).
struct Tables {
  HandleTable<JarFile> jars{0x114a};
  HandleTable<JarIteration> iterations{0x114b};
};
Tables& tables() {
  static auto* t = new Tables();  // never destroyed
  return *t;
}

std::shared_ptr<JarFile> jar_of(Runtime& rt, int64_t handle) {
  auto jar = tables().jars.get(handle);
  if (!jar) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] StrictJarFile fermé");
  return jar;
}

Handle zip_entry(Runtime& rt, const apk::ZipEntry& e, Handle name) {
  auto wide = [](uint64_t v, std::vector<uint32_t>& out) {
    out.push_back(uint32_t(v));
    out.push_back(uint32_t(v >> 32));
  };
  std::vector<uint32_t> args = {name, kNull};  // no comment
  wide(e.crc32, args);
  wide(e.compressed_size, args);
  wide(e.uncompressed_size, args);
  args.push_back(e.method);
  args.push_back(0);      // time
  args.push_back(kNull);  // extra
  wide(e.data_offset, args);
  return construct(rt, "Ljava/util/zip/ZipEntry;", "(Ljava/lang/String;Ljava/lang/String;JJJII[BJ)V", std::move(args));
}

}  // namespace

void register_framework_jar(rt::NativeRegistry& r) {
  const char* c = "Landroid/util/jar/StrictJarFile;";
  // The descriptor stays Java's, which closes it.
  r.bind(c, "nativeOpenJarFile", "(Ljava/lang/String;I)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const char* error = "Invalid file";
    try {
      const std::shared_ptr<vfs::OpenFile> file = libcore_vfs().open_file(a.i32(1));
      std::shared_ptr<JarFile> jar = JarFile::open(file->stat().size, [file](uint64_t offset, std::span<uint8_t> out) {
        for (size_t done = 0; done < out.size();) {
          const size_t n = file->read(offset + done, out.subspan(done));
          if (!n) throw std::runtime_error("archive tronquée");
          done += n;
        }
      });
      // Two entries of one name would let what is verified differ from what is run.
      std::unordered_set<std::string> names;
      bool twice = false;
      for (const apk::ZipEntry& e : jar->entries()) twice |= !names.insert(e.name).second;
      if (!twice) return rt::ret_long(tables().jars.add(std::move(jar)));
      error = "Duplicate entry";
    } catch (const vfs::VfsError&) {
      error = "I/O error";
    } catch (const std::runtime_error&) {
    }
    rt.throw_new("Ljava/io/IOException;", error);
  });
  r.bind(c, "nativeStartIteration", "(JLjava/lang/String;)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(2) == kNull) rt.throw_npe("prefix");
    auto it = std::make_shared<JarIteration>();
    it->jar = jar_of(rt, a.i64(0));
    it->prefix = rt.string_utf8(a.h(2));
    return rt::ret_long(tables().iterations.add(std::move(it)));
  });
  // null at the end, where the iteration is freed.
  r.bind(c, "nativeNextEntry", "(J)Ljava/util/zip/ZipEntry;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto it = tables().iterations.get(a.i64(0));
    if (!it) return rt::ret_obj(kNull);
    const apk::ZipEntry* found = nullptr;
    {
      std::lock_guard<std::mutex> guard(it->lock);
      const auto& entries = it->jar->entries();
      while (!found && it->next < entries.size()) {
        const apk::ZipEntry& e = entries[it->next++];
        if (e.name.starts_with(it->prefix)) found = &e;
      }
    }
    if (!found) {
      tables().iterations.remove(a.i64(0));
      return rt::ret_obj(kNull);
    }
    return rt::ret_obj(zip_entry(rt, *found, rt.new_string_utf8(found->name)));
  });
  r.bind(c, "nativeFindEntry", "(JLjava/lang/String;)Ljava/util/zip/ZipEntry;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(2) == kNull) rt.throw_npe("entryName");
    const auto jar = jar_of(rt, a.i64(0));
    const apk::ZipEntry* e = jar->find(rt.string_utf8(a.h(2)));
    return rt::ret_obj(e ? zip_entry(rt, *e, a.h(2)) : kNull);
  });
  r.bind(c, "nativeClose", "(J)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    tables().jars.remove(a.i64(0));
    return 0;
  });
}

}  // namespace aa::bridge
