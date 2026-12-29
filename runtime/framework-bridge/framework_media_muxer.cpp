// android.media.MediaMuxer natives (android_media_MediaMuxer.cpp of android-17.0.0_r1) over the MP4 writer of
// media_muxer.h, on a descriptor of its own (the application may close its one after the constructor).
//
// - OutputFormat MPEG_4 and 3GPP; HEIF is an MP4 file there too, but image/* tracks are refused. WebM and Ogg:
//   IllegalArgumentException "Muxer creation failed", as for a format the platform does not know.
// - The JNI's exceptions: "Invalid file descriptor", an IOException for a descriptor open for reading only,
//   "sample has a wrong size", and IllegalStateException for what the writer refuses.
// - A muxer released without stop finishes its file, as MediaMuxer's destruction does.
//
// Handle table: 0x1154 (one entry per muxer, in MediaMuxer.mNativeObject).
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/handles.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/media_bridge.h"
#include "framework-bridge/media_extractor.h"
#include "framework-bridge/media_muxer.h"
#include "framework-bridge/native_memory.h"
#include "vfs/vfs.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

constexpr const char* kIllegalState = "Ljava/lang/IllegalStateException;";
constexpr const char* kIllegalArgument = "Ljava/lang/IllegalArgumentException;";

// A file of the device, by a descriptor closed with the writer.
class FileSink : public media::MuxerSink {
 public:
  explicit FileSink(int32_t own_fd) : fd_(own_fd) {}
  ~FileSink() override {
    try {
      libcore_vfs().close(fd_);
    } catch (const vfs::VfsError&) {
    }
  }
  bool write_at(uint64_t offset, std::span<const uint8_t> data) override {
    try {
      while (!data.empty()) {
        const size_t n = libcore_vfs().pwrite(fd_, data, offset);
        if (n == 0) return false;
        offset += n;
        data = data.subspan(n);
      }
    } catch (const vfs::VfsError&) {
      return false;
    }
    return true;
  }

 private:
  int32_t fd_;
};

HandleTable<media::Muxer>& muxers() {
  static auto* t = new HandleTable<media::Muxer>(0x1154);  // never destroyed
  return *t;
}

std::shared_ptr<media::Muxer> muxer_of(Runtime& rt, int64_t handle) {
  auto m = muxers().get(handle);
  if (!m) rt.throw_new(kIllegalState, "Muxer was not set up correctly");
  return m;
}

Handle element(Runtime& rt, Handle array, uint32_t i) {
  uint32_t h = 0;
  std::memcpy(&h, rt.array(array, "Object[]").data.data() + size_t(i) * 4, 4);
  return Handle(h);
}

// ConvertKeyValueArraysToMessage, less the values the writer has no use for (Float).
media::Format format_of(Runtime& rt, Handle keys, Handle values) {
  media::Format f;
  const uint32_t n = keys == kNull ? 0 : rt.array(keys, "String[]").length;
  if (n != (values == kNull ? 0 : rt.array(values, "Object[]").length)) {
    rt.throw_new(kIllegalArgument, "ConvertKeyValueArraysToMessage got an error");
  }
  for (uint32_t i = 0; i < n; ++i) {
    const Handle key = element(rt, keys, i), value = element(rt, values, i);
    if (key == kNull) rt.throw_new(kIllegalArgument, "ConvertKeyValueArraysToMessage got an error");
    if (value == kNull) continue;
    const std::string name = rt.string_utf8(key);
    char type = 0;
    uint64_t bits = 0;
    if (rt.instance_of(value, rt.find_class("Ljava/lang/String;"))) {
      f.set_string(name, rt.string_utf8(value));
    } else if (rt.instance_of(value, rt.find_class("Ljava/nio/ByteBuffer;"))) {
      f.set_buffer(name, byte_buffer_bytes(rt, value));
    } else if (unbox(rt, value, type, bits)) {
      if (type == 'I') f.set_int32(name, int32_t(bits));
      if (type == 'J') f.set_int64(name, int64_t(bits));
    }
  }
  return f;
}

uint64_t setup(Runtime& rt, NativeArgs& a) {
  const int32_t fd = a.h(0) == kNull ? -1 : fd_of(rt, a.h(0));
  int32_t own = -1;
  try {
    // O_WRONLY or O_RDWR.
    if ((libcore_vfs().open_flags(fd) & 3) == 0) {
      rt.throw_new("Ljava/io/IOException;", "File descriptor is not in read-write mode or write-only mode");
    }
    own = libcore_vfs().dup(fd);
  } catch (const vfs::VfsError&) {
    rt.throw_new(kIllegalArgument, "Invalid file descriptor");
  }
  auto muxer = media::Muxer::create(a.i32(1), file_sink(own),
                                    system_property("ro.build.version.release").value_or(std::string()));
  if (!muxer) rt.throw_new(kIllegalArgument, "Muxer creation failed");
  return rt::ret_long(muxers().add(std::move(muxer)));
}

uint64_t write_sample(Runtime& rt, NativeArgs& a) {
  auto muxer = muxer_of(rt, a.i64(0));
  const int32_t track = a.i32(2), offset = a.i32(4), size = a.i32(5);
  const Handle buffer = a.h(3);
  rt.nonnull(buffer, "byteBuf");
  // GetDirectBufferAddress, else the buffer's array() (its arrayOffset ignored, as there).
  const bool direct = rt.call_virtual(buffer, "isDirect", "()Z") != 0;
  const Handle array = direct ? kNull : Handle(rt.call_virtual(buffer, "array", "()[B"));
  rt::GlobalRef keep(rt, array);
  if (!direct && array == kNull) rt.throw_new(kIllegalArgument, "byteArray is null");
  const int64_t capacity =
      direct ? int32_t(rt.call_virtual(buffer, "capacity", "()I")) : int64_t(rt.array(array, "byte[]").length);
  if (offset < 0 || size < 0 || capacity < int64_t(offset) + size) rt.throw_new(kIllegalArgument, "sample has a wrong size");
  std::span<const uint8_t> data;
  if (size > 0 && direct) {
    const rt::Object& o = *rt.object(buffer);
    const rt::Field* f = find_field(o.klass, "address", "J");
    const auto address = int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32));
    data = native_span(rt, address + offset, uint64_t(size));
  } else if (size > 0) {
    data = std::span<const uint8_t>(rt.array(array, "byte[]").data.data() + offset, size_t(size));
  }
  if (track < 0 || !muxer->write_sample(size_t(track), data, a.i64(6), uint32_t(a.i32(8)))) {
    rt.throw_new(kIllegalState, "writeSampleData returned an error");
  }
  return 0;
}

}  // namespace

std::unique_ptr<media::MuxerSink> file_sink(int32_t own_fd) { return std::make_unique<FileSink>(own_fd); }

void register_framework_media_muxer(rt::NativeRegistry& r) {
  const char* me = "Landroid/media/MediaMuxer;";
  r.bind(me, "nativeSetup", "(Ljava/io/FileDescriptor;I)J", setup, rt::ApiStatus::kPartial, "MP4 et 3GP ; ni WebM ni Ogg");
  r.bind(me, "nativeAddTrack", "(J[Ljava/lang/String;[Ljava/lang/Object;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto muxer = muxer_of(rt, a.i64(0));
    const int64_t track = muxer->add_track(format_of(rt, a.h(2), a.h(3)));
    if (track < 0) rt.throw_new(kIllegalState, "Failed to add the track to the muxer");
    return rt::ret_int(int32_t(track));
  }, rt::ApiStatus::kPartial, "H.264, HEVC, AV1, MPEG-4, H.263, AAC, AMR et métadonnées ; ni image HEIF ni Dolby Vision");
  r.bind(me, "nativeSetOrientationHint", "(JI)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!muxer_of(rt, a.i64(0))->set_orientation(a.i32(2))) rt.throw_new(kIllegalState, "Failed to set orientation hint");
    return 0;
  });
  r.bind(me, "nativeSetLocation", "(JII)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!muxer_of(rt, a.i64(0))->set_location(a.i32(2), a.i32(3))) rt.throw_new(kIllegalState, "Failed to set location");
    return 0;
  });
  r.bind(me, "nativeStart", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!muxer_of(rt, a.i64(0))->start()) rt.throw_new(kIllegalState, "Failed to start the muxer");
    return 0;
  });
  r.bind(me, "nativeWriteSampleData", "(JILjava/nio/ByteBuffer;IIJI)V", write_sample);
  r.bind(me, "nativeStop", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!muxer_of(rt, a.i64(0))->stop()) {
      rt.throw_new(kIllegalState, "Error during stop(), muxer would have stopped already");
    }
    return 0;
  });
  r.bind(me, "nativeRelease", "(J)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    muxers().remove(a.i64(0));
    return 0;
  });
}

}  // namespace aa::bridge
