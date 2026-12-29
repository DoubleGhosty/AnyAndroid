// android.media.MediaExtractor natives (android_media_MediaExtractor.cpp of android-17.0.0_r1)
// over the extractors of media_extractor.h: JMediaExtractor and its NuMediaExtractor, in this
// process (no media.extractor service).
//
// - Sources: a path or file:// URI (DataSourceFactory::CreateFromURI's FileSource), a file
//   descriptor with offset and length (FileSource on a dup of it, clamped to the file), or a
//   MediaDataSource (read through getSize and readAt at setDataSource, closed at release). A
//   source no extractor takes, or a second source, is the JNI's IOException "Failed to
//   instantiate extractor.".
// - getTrackCount, getTrackFormatNative (MediaFormat's keys as convertMetaDataToMessage makes
//   them, csd-N in ByteBuffer.wrap'ed arrays as ConvertMessageToMap does), getFileFormatNative,
//   selectTrack, unselectTrack, seekTo (SEEK_TO_PREVIOUS_SYNC, NEXT_SYNC, CLOSEST_SYNC),
//   advance, readSampleData (direct buffers, and heap buffers through array() as the JNI does),
//   getSampleTrackIndex, getSampleTime, getSampleSize, getSampleFlags, with the JNI's -1 at the
//   end and IllegalArgumentException on an error; getCachedDuration -1 and
//   hasCacheReachedEndOfStream true (a local source has no cache), getMetrics.
//
// Not done: http(s) sources (no MediaHTTPService), MediaCas (IllegalArgumentException),
// encrypted samples (getSampleCryptoInfo: false), audio presentations (an empty list).
//
// Handle table: 0x113B (one entry per extractor, in MediaExtractor.mNativeContext).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "common/log.h"
#include "common/text.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/media_bridge.h"
#include "framework-bridge/media_extractor.h"
#include "framework-bridge/native_memory.h"
#include "vfs/vfs.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

// A FileSource: a descriptor of the device's file system (its own, closed with the source)
// and the range of it the source covers.
class FileSource : public media::ByteSource {
 public:
  FileSource(int32_t fd, uint64_t offset, uint64_t length) : fd_(fd), offset_(offset), length_(length) {}
  ~FileSource() override {
    try {
      libcore_vfs().close(fd_);
    } catch (const vfs::VfsError&) {
    }
  }
  uint64_t size() override { return length_; }
  size_t read_at(uint64_t offset, std::span<uint8_t> out) override {
    if (offset >= length_) return 0;
    size_t want = size_t(std::min<uint64_t>(out.size(), length_ - offset));
    size_t done = 0;
    try {
      while (done < want) {
        size_t n = libcore_vfs().pread(fd_, out.subspan(done, want - done), offset_ + offset + done);
        if (n == 0) break;
        done += n;
      }
    } catch (const vfs::VfsError&) {
    }
    return done;
  }

 private:
  int32_t fd_;
  uint64_t offset_, length_;
};

}  // namespace

// FileSource's constructor: the offset and length clamped to the file.
std::shared_ptr<media::ByteSource> file_source(int32_t own_fd, int64_t offset, int64_t length) {
  uint64_t size = libcore_vfs().fstat(own_fd).size;
  uint64_t at = offset < 0 ? 0 : uint64_t(offset);
  uint64_t n = length < 0 ? 0 : uint64_t(length);
  if (at > size) {
    at = size;
    n = 0;
  }
  if (n > size - at) n = size - at;
  return std::make_shared<FileSource>(own_fd, at, n);
}

std::shared_ptr<media::ByteSource> data_source_copy(Runtime& rt, Handle source) {
  constexpr int64_t kMax = int64_t(256) << 20;
  std::vector<uint8_t> bytes;
  try {
    const int64_t size = int64_t(rt.call_virtual(source, "getSize", "()J"));
    const Handle buffer = rt.new_array("[B", 65536);
    rt::GlobalRef keep(rt, buffer);
    while (int64_t(bytes.size()) < (size >= 0 ? std::min(size, kMax) : kMax)) {
      const uint64_t at = bytes.size();
      const int64_t left = (size >= 0 ? size : kMax) - int64_t(at);
      const int32_t want = int32_t(std::min<int64_t>(65536, left));
      const int32_t n = int32_t(rt.call_virtual(source, "readAt", "(J[BII)I",
                                                {uint32_t(at), uint32_t(at >> 32), buffer, 0u, uint32_t(want)}));
      if (n <= 0) break;
      const auto& data = rt.array(buffer, "byte[]").data;
      bytes.insert(bytes.end(), data.begin(), data.begin() + std::min(n, want));
    }
  } catch (const rt::JavaThrow&) {
    aa::log::write_standard(2, "W/JMediaDataSource: An exception occurred in readAt()\n");
  }
  return std::make_shared<media::MemorySource>(std::move(bytes));
}

void close_data_source(Runtime& rt, Handle source) {
  try {
    rt.call_virtual(source, "close", "()V");
  } catch (const rt::JavaThrow&) {
    aa::log::write_standard(2, "W/JMediaDataSource: An exception occurred in close()\n");
  }
}

namespace {

struct Entry {
  std::unique_ptr<media::Extractor> extractor;  // null before setDataSource (mImpl)
  std::string name;                             // the extractor's, for getMetrics
  rt::GlobalRef data_source;                    // a MediaDataSource, closed at release
  // The next sample's bytes, read once for getSampleSize and readSampleData.
  const media::Sample* cached = nullptr;
  std::vector<uint8_t> bytes;
};

HandleTable<Entry>& extractors() {
  static auto* t = new HandleTable<Entry>(0x113B);  // never destroyed
  return *t;
}

rt::Field* context_field(Runtime& rt, rt::Object& o) {
  rt::Field* f = find_field(o.klass, "mNativeContext", "J");
  if (!f || f->is_static()) rt.throw_new("Ljava/lang/NoSuchFieldError;", "mNativeContext");
  return f;
}

int64_t get_context(Runtime& rt, Handle thiz) {
  rt::Object& o = rt.nonnull(thiz, "MediaExtractor");
  rt::Field* f = context_field(rt, o);
  return int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32));
}

int64_t swap_context(Runtime& rt, Handle thiz, int64_t v) {
  int64_t old = get_context(rt, thiz);
  rt::Object& o = *rt.object(thiz);
  rt::Field* f = context_field(rt, o);
  o.fields.at(f->slot) = uint32_t(uint64_t(v));
  o.fields.at(f->slot + 1) = uint32_t(uint64_t(v) >> 32);
  return old;
}

// getMediaExtractor, then the IllegalStateException of every native for a released extractor.
std::shared_ptr<Entry> entry_of(Runtime& rt, Handle thiz) {
  auto e = extractors().get(get_context(rt, thiz));
  if (!e) rt.throw_new("Ljava/lang/IllegalStateException;");
  return e;
}

[[noreturn]] void illegal_argument(Runtime& rt) { rt.throw_new("Ljava/lang/IllegalArgumentException;"); }

[[noreturn]] void failed_to_instantiate(Runtime& rt) {
  rt.throw_new("Ljava/io/IOException;", "Failed to instantiate extractor.");
}

void log_line(const std::string& line) {
  aa::log::write_standard(2, line);
}

// initMediaExtractor: the extractor for the source; false when MediaExtractorFactory finds none.
bool try_attach(Entry& e, std::shared_ptr<media::ByteSource> source) {
  media::Container container;
  std::string why;
  if (!media::open_container(*source, container, &why)) {
    log_line("E/NuMediaExtractor: initMediaExtractor: failed to create MediaExtractor (" + why + ")\n");
    return false;
  }
  e.name = container.extractor;
  e.extractor = std::make_unique<media::Extractor>(std::move(source), std::move(container));
  return true;
}

// The same, or the JNI's IOException.
void attach(Runtime& rt, Entry& e, std::shared_ptr<media::ByteSource> source) {
  if (!try_attach(e, std::move(source))) failed_to_instantiate(rt);
}

void release(Runtime& rt, Handle thiz) {
  int64_t old = swap_context(rt, thiz, 0);
  auto e = extractors().get(old);
  if (old != 0) extractors().remove(old);
  if (!e) return;
  e->extractor.reset();
  // JMediaDataSource::close: the application's source is closed with the extractor's.
  if (e->data_source.get() != kNull) {
    close_data_source(rt, e->data_source.get());
    e->data_source = rt::GlobalRef();
  }
}

Handle new_map(Runtime& rt) { return construct(rt, "Ljava/util/HashMap;", "()V", {}); }

void put(Runtime& rt, Handle map, const std::string& key, Handle value) {
  rt::GlobalRef keep(rt, value);
  rt.call_virtual(map, "put", "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;",
                  {rt.new_string_utf8(key), value});
}

}  // namespace

// ConvertMessageToMap: Integer, Long, String, and ByteBuffer.wrap of a copy for a buffer.
Handle format_map(Runtime& rt, const media::Format& format) {
  Handle map = new_map(rt);
  rt::GlobalRef keep(rt, map);
  for (const media::FormatEntry& e : format.entries()) {
    const media::FormatValue& v = e.value;
    Handle value = kNull;
    switch (v.type) {
      case media::FormatValue::Type::kInt32:
        value = box(rt, 'I', uint32_t(int32_t(v.number)));
        break;
      case media::FormatValue::Type::kInt64:
        value = box(rt, 'J', uint64_t(v.number));
        break;
      case media::FormatValue::Type::kString:
        value = rt.new_string_utf8(v.text);
        break;
      case media::FormatValue::Type::kBuffer: {
        Handle array = rt.new_array("[B", int32_t(v.bytes.size()));
        rt::GlobalRef keep_array(rt, array);
        if (!v.bytes.empty()) std::memcpy(rt.array(array, "byte[]").data.data(), v.bytes.data(), v.bytes.size());
        value = Handle(rt.call_static("Ljava/nio/ByteBuffer;", "wrap", "([B)Ljava/nio/ByteBuffer;", {array}));
        break;
      }
    }
    put(rt, map, e.key, value);
  }
  return map;
}

namespace {

// The next sample (fetchAllTrackSamples): -1 for the JNI at the end, IllegalArgumentException
// on an error; its bytes read once.
bool next_sample(Runtime& rt, Entry& e, size_t* track, const media::Sample** sample, bool want_bytes) {
  if (!e.extractor) return false;  // no source: no track selected, the end
  media::Extractor::Status status = e.extractor->current(track, sample);
  if (status == media::Extractor::Status::kEndOfStream) return false;
  if (status == media::Extractor::Status::kError) illegal_argument(rt);
  if (want_bytes && e.cached != *sample) {
    const media::Track& t = e.extractor->container().tracks[*track];
    if (!media::read_sample(e.extractor->source(), t, **sample, e.bytes)) {
      e.cached = nullptr;
      log_line("W/NuMediaExtractor: read on track " + std::to_string(*track) + " failed with error -1004\n");
      illegal_argument(rt);  // AMEDIA_ERROR_IO
    }
    e.cached = *sample;
  }
  return true;
}

int64_t long_field(Runtime& rt, Handle obj, const char* name) {
  rt::Object& o = rt.nonnull(obj, name);
  rt::Field* f = find_field(o.klass, name, "J");
  if (!f || f->is_static()) return 0;
  return int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32));
}

}  // namespace

void register_framework_media_extractor(rt::NativeRegistry& r) {
  const char* me = "Landroid/media/MediaExtractor;";
  // native_init looks up mNativeContext and CryptoInfo's methods: nothing to do here.
  r.bind(me, "native_init", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(me, "native_setup", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int64_t old = swap_context(rt, a.h(0), extractors().add(std::make_shared<Entry>()));
    if (old != 0) extractors().remove(old);
    return 0;
  });
  r.bind(me, "release", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    release(rt, a.h(0));
    return 0;
  });
  r.bind(me, "native_finalize", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    release(rt, a.h(0));
    return 0;
  });

  // --- Sources --------------------------------------------------------------------------------
  r.bind(me, "nativeSetDataSource", "(Landroid/os/IBinder;Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;)V",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    if (a.h(2) == kNull) illegal_argument(rt);
    if (e->extractor) failed_to_instantiate(rt);  // NuMediaExtractor::setDataSource: -EINVAL
    std::string path = text::utf16_to_utf8(a.str(2));
    // CreateFromURI: file:// or a file name (http and https need the MediaHTTPService).
    if (path.rfind("file://", 0) == 0) path = path.substr(7);
    if (path.rfind("http://", 0) == 0 || path.rfind("https://", 0) == 0) {
      log_line("E/NuMediaExtractor: [AnyAndroid] pas de source http : " + path + "\n");
      failed_to_instantiate(rt);
    }
    int32_t fd = -1;
    try {
      fd = libcore_vfs().open(path, 0 /* O_RDONLY */, 0);
    } catch (const vfs::VfsError&) {
      failed_to_instantiate(rt);  // -ENOENT
    }
    std::shared_ptr<media::ByteSource> source;
    try {
      source = file_source(fd, 0, INT64_MAX);
    } catch (const vfs::VfsError&) {
      libcore_vfs().close(fd);
      failed_to_instantiate(rt);
    }
    attach(rt, *e, std::move(source));
    return 0;
  }, rt::ApiStatus::kPartial, "MP4, ADTS, MP3, Ogg et WAV ; pas de source http");
  r.bind(me, "setDataSource", "(Ljava/io/FileDescriptor;JJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    if (a.h(1) == kNull) illegal_argument(rt);
    if (e->extractor) failed_to_instantiate(rt);
    int32_t fd = fd_of(rt, a.h(1));
    std::shared_ptr<media::ByteSource> source;
    int32_t own = -1;
    try {
      own = libcore_vfs().dup(fd);
      source = file_source(own, a.i64(2), a.i64(4));
    } catch (const vfs::VfsError&) {
      if (own >= 0) libcore_vfs().close(own);
      failed_to_instantiate(rt);  // FileSource::initCheck
    }
    attach(rt, *e, std::move(source));
    return 0;
  }, rt::ApiStatus::kPartial, "MP4, ADTS, MP3, Ogg et WAV");
  // JMediaDataSource: the application's MediaDataSource, read through getSize and readAt.
  r.bind(me, "setDataSource", "(Landroid/media/MediaDataSource;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    Handle callback = a.h(1);
    if (callback == kNull) illegal_argument(rt);
    if (e->extractor) failed_to_instantiate(rt);
    if (!try_attach(*e, data_source_copy(rt, callback))) {
      // The bridge is cleared first: the application's source is closed before the IOException.
      close_data_source(rt, callback);
      failed_to_instantiate(rt);
    }
    e->data_source = rt::GlobalRef(rt, callback);
    return 0;
  }, rt::ApiStatus::kPartial, "lue en entier à setDataSource (256 Mio au plus)");
  r.bind(me, "nativeSetMediaCas", "(Landroid/os/IHwBinder;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    entry_of(rt, a.h(0));
    rt.throw_new("Ljava/lang/IllegalArgumentException;", "Failed to set MediaCas on extractor.");
  }, rt::ApiStatus::kUnsupported, "pas de MediaCas");

  // --- Tracks and formats ---------------------------------------------------------------------
  r.bind(me, "getTrackCount", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    return rt::ret_int(e->extractor ? int32_t(e->extractor->track_count()) : 0);
  });
  r.bind(me, "getTrackFormatNative", "(I)Ljava/util/Map;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    int32_t index = a.i32(1);
    if (!e->extractor || index < 0 || size_t(index) >= e->extractor->track_count()) illegal_argument(rt);
    const media::Track& t = e->extractor->container().tracks[size_t(index)];
    if (!t.format_valid) illegal_argument(rt);
    return rt::ret_obj(format_map(rt, t.format));
  });
  r.bind(me, "getFileFormatNative", "()Ljava/util/Map;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    // An extractor that failed after it was chosen has no type (MP3): -EINVAL.
    if (!e->extractor || !e->extractor->container().format.find("mime")) illegal_argument(rt);
    return rt::ret_obj(format_map(rt, e->extractor->container().format));
  });
  r.bind(me, "selectTrack", "(I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    int32_t index = a.i32(1);
    if (!e->extractor || index < 0 || !e->extractor->select_track(size_t(index))) illegal_argument(rt);
    return 0;
  });
  r.bind(me, "unselectTrack", "(I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    int32_t index = a.i32(1);
    if (!e->extractor || index < 0 || !e->extractor->unselect_track(size_t(index))) illegal_argument(rt);
    e->cached = nullptr;
    return 0;
  });

  // --- Samples --------------------------------------------------------------------------------
  // The JNI accepts SEEK_TO_PREVIOUS_SYNC, SEEK_TO_NEXT_SYNC and SEEK_TO_CLOSEST_SYNC.
  r.bind(me, "seekTo", "(JI)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    int32_t mode = a.i32(3);
    if (mode < 0 || mode > 2) illegal_argument(rt);
    if (e->extractor) e->extractor->seek_to(a.i64(1), media::SeekMode(mode));
    e->cached = nullptr;
    return 0;
  });
  r.bind(me, "advance", "()Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    if (!e->extractor) return rt::ret_bool(false);
    media::Extractor::Status status = e->extractor->advance();
    e->cached = nullptr;
    if (status == media::Extractor::Status::kError) illegal_argument(rt);
    return rt::ret_bool(status == media::Extractor::Status::kOk);
  });
  r.bind(me, "readSampleData", "(Ljava/nio/ByteBuffer;I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    Handle buffer = a.h(1);
    int32_t offset = a.i32(2);
    // GetDirectBufferAddress, else the buffer's array() (its arrayOffset ignored, as there).
    rt.nonnull(buffer, "byteBuf");
    bool direct = rt.call_virtual(buffer, "isDirect", "()Z") != 0;
    int64_t address = 0;
    Handle array = kNull;
    uint64_t capacity = 0;
    if (direct) {
      address = long_field(rt, buffer, "address");
      capacity = uint64_t(int32_t(rt.call_virtual(buffer, "capacity", "()I")));
    } else {
      array = Handle(rt.call_virtual(buffer, "array", "()[B"));
      if (array == kNull) illegal_argument(rt);  // INVALID_OPERATION
      capacity = rt.array(array, "byte[]").length;
    }
    rt::GlobalRef keep(rt, array);
    if (offset < 0 || capacity < uint64_t(offset)) illegal_argument(rt);  // -ERANGE
    size_t track = 0;
    const media::Sample* sample = nullptr;
    if (!next_sample(rt, *e, &track, &sample, true)) return rt::ret_int(-1);
    size_t size = e->bytes.size();
    if (capacity - uint64_t(offset) < size) illegal_argument(rt);  // -ENOMEM
    if (size > 0) {
      if (direct) {
        if (!is_native_address(address)) illegal_argument(rt);
        std::memcpy(native_span(rt, address + offset, size, true).data(), e->bytes.data(), size);
      } else {
        std::memcpy(rt.array(array, "byte[]").data.data() + offset, e->bytes.data(), size);
      }
    }
    rt.call_virtual(buffer, "limit", "(I)Ljava/nio/Buffer;", {uint32_t(offset + int32_t(size))});
    rt.call_virtual(buffer, "position", "(I)Ljava/nio/Buffer;", {uint32_t(offset)});
    return rt::ret_int(int32_t(size));
  });
  r.bind(me, "getSampleTrackIndex", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    size_t track = 0;
    const media::Sample* sample = nullptr;
    if (!next_sample(rt, *e, &track, &sample, false)) return rt::ret_int(-1);
    return rt::ret_int(int32_t(track));
  });
  r.bind(me, "getSampleTime", "()J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    size_t track = 0;
    const media::Sample* sample = nullptr;
    if (!next_sample(rt, *e, &track, &sample, false)) return rt::ret_long(-1);
    return rt::ret_long(sample->time_us);
  });
  // The size of the bytes readSampleData gives (H.264 and HEVC after their conversion).
  r.bind(me, "getSampleSize", "()J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    size_t track = 0;
    const media::Sample* sample = nullptr;
    if (!next_sample(rt, *e, &track, &sample, true)) return rt::ret_long(-1);
    return rt::ret_long(int64_t(e->bytes.size()));
  });
  r.bind(me, "getSampleFlags", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    size_t track = 0;
    const media::Sample* sample = nullptr;
    if (!next_sample(rt, *e, &track, &sample, false)) return rt::ret_int(-1);
    return rt::ret_int(sample->sync ? 1 : 0);  // SAMPLE_FLAG_SYNC
  });
  r.bind(me, "getSampleCryptoInfo", "(Landroid/media/MediaCodec$CryptoInfo;)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    entry_of(rt, a.h(0));
    return rt::ret_bool(false);  // no encrypted sample (kKeyEncryptedSizes)
  });
  // NuMediaExtractor::getCachedDuration: false for a source without a cache.
  r.bind(me, "getCachedDuration", "()J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    entry_of(rt, a.h(0));
    return rt::ret_long(-1);
  });
  r.bind(me, "hasCacheReachedEndOfStream", "()Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    entry_of(rt, a.h(0));
    return rt::ret_bool(true);
  });
  r.bind(me, "native_getAudioPresentations", "(I)Ljava/util/List;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    entry_of(rt, a.h(0));
    return rt::ret_obj(construct(rt, "Ljava/util/ArrayList;", "()V", {}));
  });
  // RemoteMediaExtractor's metrics item: the extractor's name, the container's type, the tracks.
  r.bind(me, "native_getMetrics", "()Landroid/os/PersistableBundle;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    if (!e->extractor) return rt::ret_obj(kNull);
    Handle bundle = construct(rt, "Landroid/os/PersistableBundle;", "()V", {});
    rt::GlobalRef keep(rt, bundle);
    const media::FormatValue* mime = e->extractor->container().format.find("mime");
    rt.call_virtual(bundle, "putString", "(Ljava/lang/String;Ljava/lang/String;)V",
                    {rt.new_string_utf8("android.media.mediaextractor.fmt"), rt.new_string_utf8(e->name)});
    rt.call_virtual(bundle, "putString", "(Ljava/lang/String;Ljava/lang/String;)V",
                    {rt.new_string_utf8("android.media.mediaextractor.mime"), rt.new_string_utf8(mime ? mime->text : "")});
    rt.call_virtual(bundle, "putInt", "(Ljava/lang/String;I)V",
                    {rt.new_string_utf8("android.media.mediaextractor.ntrk"), uint32_t(e->extractor->track_count())});
    rt.call_virtual(bundle, "putString", "(Ljava/lang/String;Ljava/lang/String;)V",
                    {rt.new_string_utf8("android.media.mediaextractor.entry"), rt.new_string_utf8("sdk")});
    return rt::ret_obj(bundle);
  });
  r.bind(me, "native_setLogSessionId", "(Ljava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    entry_of(rt, a.h(0));
    return 0;
  });
}

}  // namespace aa::bridge
