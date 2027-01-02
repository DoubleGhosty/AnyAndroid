// The PC's clipboard and the device's are one (bridge.h, HostClipboard): what ClipboardService asks the host.
// Nothing is read before an application that may read the clipboard asks for it.
#include <bit>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "common/text.h"
#include "framework-bridge/bridge.h"
#include "framework-bridge/input_dispatcher.h"
#include "framework-bridge/internal.h"
#include "vfs/vfs.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

std::mutex host_clipboard_lock;
std::optional<HostClipboard>& slot() {
  static auto* s = new std::optional<HostClipboard>;  // never destroyed
  return *s;
}

std::optional<HostClipboard> host_clipboard() {
  std::lock_guard<std::mutex> guard(host_clipboard_lock);
  return slot();
}

// The files of the PC that the device has, by the number HostFiles knows them by: those of the clipboard, and those of
// the last drag. Where they are on the PC is told to no application.
struct GivenFile {
  bool dragged = false;
  std::shared_ptr<const HostClipFile> file;
};
std::mutex given_files_lock;
std::map<int32_t, GivenFile>& given_files() {
  static auto* files = new std::map<int32_t, GivenFile>;  // never destroyed
  return *files;
}

uint64_t size_of(const HostClipFile& f) {
  if (f.path.empty()) return f.bytes.size();
  std::error_code ec;
  const uint64_t size = std::filesystem::file_size(f.path, ec);
  return ec ? 0 : size;
}

// The files as four strings each: number, name, size, and MIME type or "". They take the place of those before them.
std::vector<std::u16string> give_files(std::vector<HostClipFile> files, bool dragged) {
  static int32_t last = 0;
  std::vector<std::u16string> out;
  std::lock_guard<std::mutex> guard(given_files_lock);
  std::erase_if(given_files(), [dragged](const auto& f) { return f.second.dragged == dragged; });
  for (HostClipFile& f : files) {
    const int32_t id = ++last;
    for (const std::string& s : {std::to_string(id), text::utf16_to_utf8(f.name), std::to_string(size_of(f)), f.type}) {
      out.push_back(text::utf8_to_utf16(s));
    }
    given_files()[id] = {dragged, std::make_shared<const HostClipFile>(std::move(f))};
  }
  return out;
}

// An open file of its own for each reader, read-only.
std::shared_ptr<vfs::OpenFile> open_given_file(const HostClipFile& f) {
  if (!f.path.empty()) return vfs::host_files_mount({{"file", f.path}})->open("/file", vfs::kO_RDONLY, 0);
  auto memory = vfs::shared_memory(f.bytes.size());
  memory->write(0, f.bytes);
  memory->set_prot_mask(1);  // PROT_READ
  return memory;
}

// The clip as HostFiles.clip reads it: its text, its HTML or null, "" when it is a secret or null, then its files.
Handle java_clip(Runtime& rt, HostClip clip, bool dragged) {
  std::vector<std::u16string> files;
  rt.run_blocking([&] { files = give_files(std::move(clip.files), dragged); });
  const Handle out = rt.new_array("[Ljava/lang/String;", 3 + files.size());
  rt::GlobalRef keep(rt, out);
  const auto put = [&](size_t i, const std::u16string& s) {
    const Handle h = rt.new_string(s);
    std::memcpy(rt.array(out, "String[]").data.data() + i * 4, &h, 4);
  };
  put(0, clip.text);
  if (!clip.html.empty()) put(1, clip.html);
  if (clip.sensitive) put(2, {});
  for (size_t i = 0; i < files.size(); ++i) put(3 + i, files[i]);
  return out;
}

}  // namespace

void set_host_clipboard(HostClipboard clipboard) {
  std::lock_guard<std::mutex> guard(host_clipboard_lock);
  slot() = std::move(clipboard);
}

void host_clipboard_changed() {
  run_on_dispatcher([](Runtime& rt) {
    rt.call_static("Laa/host/services/ClipboardService;", "hostClipboardChanged", "()V", {});
  });
}

void host_drag(HostDrag step, float x, float y, HostClip clip) {
  run_on_dispatcher([step, x, y, clip = std::make_shared<HostClip>(std::move(clip))](Runtime& rt) {
    rt::GlobalRef dragged(rt, step == HostDrag::kEnter ? java_clip(rt, std::move(*clip), true) : kNull);
    rt.call_static("Laa/host/services/DragDrop;", "onHostDrag", "(IFF[Ljava/lang/String;)V",
                   {uint32_t(step), std::bit_cast<uint32_t>(x), std::bit_cast<uint32_t>(y), dragged.get()});
  });
}

void register_host_clipboard(rt::NativeRegistry& r) {
  const char* service = "Laa/host/services/ClipboardService;";
  r.bind(service, "nativeHostFocused", "()Z", [](Runtime&, NativeArgs&) -> uint64_t {
    const auto host = host_clipboard();
    return rt::ret_bool(!host || host->focused());
  });
  // 0 without a clipboard of the host.
  r.bind(service, "nativeHostSequence", "()I", [](Runtime&, NativeArgs&) -> uint64_t {
    const auto host = host_clipboard();
    return rt::ret_int(host ? int32_t(host->sequence()) : 0);
  });
  // java_clip, null while another program keeps the clipboard.
  r.bind(service, "nativeReadHostClip", "()[Ljava/lang/String;", [](Runtime& rt, NativeArgs&) -> uint64_t {
    const auto host = host_clipboard();
    std::optional<HostClip> clip;
    if (host) rt.run_blocking([&] { clip = host->read(); });  // another program may hold the clipboard a moment
    return rt::ret_obj(clip ? java_clip(rt, std::move(*clip), false) : kNull);
  });
  // The clipboard's number after the change, 0 when the host refused it.
  r.bind(service, "nativeWriteHostClip", "(Ljava/lang/String;Ljava/lang/String;Z)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const auto host = host_clipboard();
    if (!host) return 0;
    HostClip clip;
    if (a.h(0) != kNull) clip.text = rt.string_value(a.h(0));
    if (a.h(1) != kNull) clip.html = rt.string_value(a.h(1));
    clip.sensitive = a.i32(2) != 0;
    uint32_t sequence = 0;
    rt.run_blocking([&] {
      give_files({}, false);
      sequence = host->write(clip);
    });
    return rt::ret_int(int32_t(sequence));
  });
  // The same with a picture.
  r.bind(service, "nativeWriteHostPicture", "([BZ)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const auto host = host_clipboard();
    if (!host) return 0;
    HostClip clip;
    const auto& data = rt.array(a.h(0), "byte[]").data;
    clip.files.push_back({u"image", {}, {}, std::vector<uint8_t>(data.begin(), data.end())});
    clip.sensitive = a.i32(1) != 0;
    uint32_t sequence = 0;
    rt.run_blocking([&] {
      give_files({}, false);
      sequence = host->write(clip);
    });
    return rt::ret_int(int32_t(sequence));
  });
  // A descriptor of the file, for reading; -1 when it is no longer in the clip, or cannot be read.
  r.bind("Laa/host/services/HostFiles;", "nativeOpen", "(I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::shared_ptr<const HostClipFile> file;
    {
      std::lock_guard<std::mutex> guard(given_files_lock);
      const auto it = given_files().find(a.i32(0));
      if (it == given_files().end()) return rt::ret_int(-1);
      file = it->second.file;
    }
    std::shared_ptr<vfs::OpenFile> open;
    try {
      rt.run_blocking([&] { open = open_given_file(*file); });
    } catch (const vfs::VfsError&) {
      return rt::ret_int(-1);
    }
    return rt::ret_int(libcore_vfs().install(std::move(open), vfs::kO_RDONLY, "/dev/host_file"));
  });
}

}  // namespace aa::bridge
