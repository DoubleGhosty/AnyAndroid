// android.media.MediaCodec and MediaCodecList natives (android_media_MediaCodec.cpp and
// android_media_MediaCodecList.cpp of android-17.0.0_r1) over the decoders of media_codec_mf.h:
// what libstagefright's MediaCodec does with a software codec in ByteBuffer mode.
//
// - MediaCodecList lists c2.android.aac.decoder and c2.android.avc.decoder when Media Foundation
//   has their decoders, with the limits of media_codecs_google_c2_*.xml (CodecCapsLegacyImpl
//   built from them, as the JNI's getCodecCapabilities does): findDecoderForFormat finds them.
// - MediaCodec: native_setup by type or by name (or the OMX alias), configure, start, stop, flush,
//   reset, release; input and output buffers in native memory (direct ByteBuffers: getBuffer,
//   getBuffers), dequeueInputBuffer, queueInputBuffer, dequeueOutputBuffer (with
//   INFO_OUTPUT_FORMAT_CHANGED before the first output, INFO_OUTPUT_BUFFERS_CHANGED when the
//   output buffers grow), releaseOutputBuffer, getFormatNative; the asynchronous mode
//   (setCallback: onInputBufferAvailable, onOutputBufferAvailable, onOutputFormatChanged,
//   onError posted to the codec's EventHandler, as JMediaCodec::handleCallback does).
//   Decoding happens in queueInputBuffer, on the caller's thread; a decoding error is sticky,
//   thrown as MediaCodec.CodecException by the next dequeue (or reported by onError).
//
// Not done: encoders, output to a Surface (a codec configured with one decodes into its own
// buffers; releaseOutputBuffer(render) shows nothing and getOutputBuffer answers null, as with
// a surface), getOutputImage (null), the block model (LinearBlock), MediaCrypto and tunneling.
//
// Handle table: 0x113A (one entry per codec, in MediaCodec.mNativeContext).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <string>
#include <vector>

#include "framework-bridge/handles.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/media_bridge.h"
#include "framework-bridge/media_codec_mf.h"
#include "framework-bridge/native_memory.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

constexpr int32_t kTryAgainLater = -1, kOutputFormatChanged = -2, kOutputBuffersChanged = -3;
// MediaCodec.EVENT_CALLBACK and its CB_* codes.
constexpr int32_t kEventCallback = 1, kCbInputAvailable = 1, kCbOutputAvailable = 2, kCbError = 3, kCbFormatChange = 4;
// utils/Errors.h and MediaErrors.h, as CodecException.getErrorCode reports them.
constexpr int32_t kUnknownError = int32_t(0x80000000u), kEacces = -13, kEinval = -22;
constexpr int32_t kConfigureEncode = 1, kConfigureBlockModel = 2;
// Buffers of a codec (CCodec's input and output arrays) and the decoded buffers waiting for an
// output buffer beyond which no input buffer is handed out.
constexpr size_t kInputBuffers = 4, kOutputBuffers = 4, kMaxPending = 4;

enum class State { kInitialized, kConfigured, kStarted, kFlushed };

struct Buffer {
  int64_t address = 0;  // native memory region (native_memory.h), 0 before start
  uint64_t capacity = 0;
  bool owned = false;   // by the application (dequeued, or announced to the callback)
  bool regrow = false;  // reallocate at release: the output buffers grew meanwhile
  int32_t size = 0;     // output: the decoded bytes, their time and flags
  int64_t pts_us = 0;
  int32_t flags = 0;
  media::OutputFormat format;
};

// The natives run with the GIL held and call no Java code while they change a codec (Java
// calls come before, or after with copies), so the GIL alone serialises them: a lock of the
// codec's own would deadlock with a thread that waits for it with the GIL while a Java call
// of its holder hands the GIL over at a safepoint.
struct Codec {
  const media::CodecDescription* description = nullptr;
  State state = State::kInitialized;
  bool async = false;
  bool surface = false;
  media::CodecConfig config;
  int32_t max_input_size = 0;
  std::unique_ptr<media::Decoder> decoder;
  std::vector<Buffer> inputs, outputs;
  uint64_t output_capacity = 0;
  std::deque<media::DecodedBuffer> pending;
  media::OutputFormat output_format;
  std::string error;  // sticky decoding error
};

HandleTable<Codec>& codecs() {
  static auto* t = new HandleTable<Codec>(0x113A);  // never destroyed
  return *t;
}

// --- Java plumbing ------------------------------------------------------------------------------

rt::Field* field_or_throw(Runtime& rt, rt::Class* cls, const char* name, const char* type) {
  rt::Field* f = find_field(cls, name, type);
  if (!f || f->is_static()) rt.throw_new("Ljava/lang/NoSuchFieldError;", name);
  return f;
}

int64_t get_context(Runtime& rt, Handle thiz) {
  rt::Object& o = rt.nonnull(thiz, "MediaCodec");
  rt::Field* f = field_or_throw(rt, o.klass, "mNativeContext", "J");
  return int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32));
}

int64_t swap_context(Runtime& rt, Handle thiz, int64_t v) {
  int64_t old = get_context(rt, thiz);
  rt::Object& o = *rt.object(thiz);
  rt::Field* f = field_or_throw(rt, o.klass, "mNativeContext", "J");
  o.fields.at(f->slot) = uint32_t(uint64_t(v));
  o.fields.at(f->slot + 1) = uint32_t(uint64_t(v) >> 32);
  return old;
}

void set_int_field(Runtime& rt, Handle obj, const char* name, int32_t v) {
  rt::Object& o = rt.nonnull(obj, name);
  o.fields.at(field_or_throw(rt, o.klass, name, "I")->slot) = uint32_t(v);
}

// getMediaCodec, then throwExceptionAsNecessary(INVALID_OPERATION) for a released codec.
std::shared_ptr<Codec> codec_of(Runtime& rt, Handle thiz) {
  auto c = codecs().get(get_context(rt, thiz));
  if (!c) rt.throw_new("Ljava/lang/IllegalStateException;");
  return c;
}

[[noreturn]] void throw_codec_exception(Runtime& rt, int32_t err, const std::string& detail) {
  // throwCodecException: CodecException(errorCode, actionCode, detailMessage), fatal (0).
  char text[32];
  std::snprintf(text, sizeof text, "Error %#x", static_cast<unsigned>(err));
  throw rt::JavaThrow{construct(rt, "Landroid/media/MediaCodec$CodecException;", "(IILjava/lang/String;)V",
                                {uint32_t(err), 0u, rt.new_string_utf8(std::string(text) + ", " + detail)})};
}

Handle new_map(Runtime& rt) { return construct(rt, "Ljava/util/HashMap;", "()V", {}); }

void put(Runtime& rt, Handle map, const char* key, Handle value) {
  rt.call_virtual(map, "put", "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;",
                  {rt.new_string_utf8(key), value});
}

void put_int(Runtime& rt, Handle map, const char* key, int32_t v) { put(rt, map, key, box(rt, 'I', uint32_t(v))); }

void put_string(Runtime& rt, Handle map, const char* key, const std::string& v) {
  put(rt, map, key, rt.new_string_utf8(v));
}

// The keys CCodec reports for a decoder's output (KEY_MIME, sample rate and channels with
// KEY_PCM_ENCODING ENCODING_PCM_16BIT; picture size, stride, slice height, color format, crop).
Handle output_format_map(Runtime& rt, const media::OutputFormat& f) {
  Handle map = new_map(rt);
  rt::GlobalRef keep(rt, map);
  if (f.audio) {
    put_string(rt, map, "mime", "audio/raw");
    put_int(rt, map, "sample-rate", f.sample_rate);
    put_int(rt, map, "channel-count", f.channels);
    put_int(rt, map, "pcm-encoding", 2);
  } else {
    put_string(rt, map, "mime", "video/raw");
    put_int(rt, map, "width", f.width);
    put_int(rt, map, "height", f.height);
    put_int(rt, map, "stride", f.stride);
    put_int(rt, map, "slice-height", f.slice_height);
    put_int(rt, map, "color-format", f.color_format);
    put_int(rt, map, "crop-left", 0);
    put_int(rt, map, "crop-top", 0);
    put_int(rt, map, "crop-right", f.width - 1);
    put_int(rt, map, "crop-bottom", f.height - 1);
  }
  return map;
}

struct Configuration {
  media::CodecConfig config;
  int32_t max_input_size = 0;
};

Handle input_format_map(Runtime& rt, const Configuration& c) {
  Handle map = new_map(rt);
  rt::GlobalRef keep(rt, map);
  put_string(rt, map, "mime", c.config.mime);
  if (c.config.mime.rfind("audio/", 0) == 0) {
    put_int(rt, map, "sample-rate", c.config.sample_rate);
    put_int(rt, map, "channel-count", c.config.channels);
  } else {
    put_int(rt, map, "width", c.config.width);
    put_int(rt, map, "height", c.config.height);
  }
  put_int(rt, map, "max-input-size", c.max_input_size);
  return map;
}

// The bytes of a ByteBuffer from its position to its limit (a csd-N value).
std::vector<uint8_t> byte_buffer_bytes(Runtime& rt, Handle buffer) {
  Handle dup = Handle(rt.call_virtual(buffer, "duplicate", "()Ljava/nio/ByteBuffer;"));
  rt::GlobalRef keep(rt, dup);
  int32_t n = int32_t(rt.call_virtual(dup, "remaining", "()I"));
  if (n <= 0) return {};
  Handle array = rt.new_array("[B", n);
  rt::GlobalRef keep_array(rt, array);
  rt.call_virtual(dup, "get", "([B)Ljava/nio/ByteBuffer;", {array});
  const auto& data = rt.array(array, "byte[]").data;
  return std::vector<uint8_t>(data.begin(), data.begin() + n);
}

// JMediaCodec::createByteBufferFromABuffer: a direct buffer over the codec's memory, in native
// order, read-only for an output; cleared (0 to capacity), or the range of the data.
Handle byte_buffer(Runtime& rt, int64_t address, uint64_t capacity, bool read_only, int32_t position, int32_t limit) {
  Handle b = construct(rt, "Ljava/nio/DirectByteBuffer;", "(JI)V",
                       {uint32_t(uint64_t(address)), uint32_t(uint64_t(address) >> 32), uint32_t(capacity)});
  rt::GlobalRef keep(rt, b);
  Handle order = Handle(rt.call_static("Ljava/nio/ByteOrder;", "nativeOrder", "()Ljava/nio/ByteOrder;"));
  rt.call_virtual(b, "order", "(Ljava/nio/ByteOrder;)Ljava/nio/ByteBuffer;", {order});
  Handle result = b;
  if (read_only) result = Handle(rt.call_virtual(b, "asReadOnlyBuffer", "()Ljava/nio/ByteBuffer;"));
  rt::GlobalRef keep_result(rt, result);
  rt.call_virtual(result, "limit", "(I)Ljava/nio/Buffer;", {uint32_t(limit)});
  rt.call_virtual(result, "position", "(I)Ljava/nio/Buffer;", {uint32_t(position)});
  return result;
}

// --- Buffers ------------------------------------------------------------------------------------

void free_buffers(Runtime& rt, std::vector<Buffer>& buffers) {
  for (Buffer& b : buffers) {
    if (b.address) native_free(rt, b.address);
  }
  buffers.clear();
}

void allocate(Runtime& rt, Buffer& b, uint64_t capacity) {
  if (b.address) native_free(rt, b.address);
  b.address = 0;
  b.address = native_alloc(rt, capacity);
  b.capacity = capacity;
  b.regrow = false;
}

void stop_codec(Runtime& rt, Codec& c) {
  free_buffers(rt, c.inputs);
  free_buffers(rt, c.outputs);
  c.decoder.reset();
  c.pending.clear();
  c.error.clear();
  c.state = State::kInitialized;
}

// Something for the Java side, done once the codec's state is settled.
struct Event {
  int32_t what = 0;  // CB_*
  int32_t index = 0;
  Buffer info;
  media::OutputFormat format;
  std::string error;
};

// Larger output buffers when the next decoded buffer does not fit (a picture bigger than the
// configured size): those the application holds are reallocated when it releases them.
bool grow_outputs(Runtime& rt, Codec& c) {
  size_t needed = c.pending.front().data.size();
  if (needed <= c.output_capacity) return false;
  c.output_capacity = needed;
  for (Buffer& b : c.outputs) {
    if (b.owned) {
      b.regrow = true;
    } else {
      allocate(rt, b, c.output_capacity);
    }
  }
  return true;
}

// A free output buffer for the next decoded buffer (the end of the stream included), filled;
// false when none is free.
bool place_output(Runtime& rt, Codec& c, int32_t& index) {
  const media::DecodedBuffer& next = c.pending.front();
  for (size_t i = 0; i < c.outputs.size(); ++i) {
    Buffer& b = c.outputs[i];
    if (b.owned || b.capacity < next.data.size()) continue;
    if (!next.data.empty()) {
      std::memcpy(native_span(rt, b.address, next.data.size(), true).data(), next.data.data(), next.data.size());
    }
    b.owned = true;
    b.size = int32_t(next.data.size());
    b.pts_us = next.pts_us;
    b.flags = next.eos ? int32_t(media::kFlagEndOfStream) : 0;
    b.format = c.output_format;
    c.pending.pop_front();
    index = int32_t(i);
    return true;
  }
  return false;
}

// Asynchronous mode: the decoded buffers to their output buffers, then the free input buffers,
// as callbacks.
void async_progress(Runtime& rt, Codec& c, std::vector<Event>& events) {
  if (!c.async || c.state != State::kStarted) return;
  while (!c.pending.empty()) {
    if (c.pending.front().format_change) {
      c.output_format = c.pending.front().format;
      c.pending.pop_front();
      Event e;
      e.what = kCbFormatChange;
      e.format = c.output_format;
      events.push_back(std::move(e));
      continue;
    }
    int32_t index = 0;
    grow_outputs(rt, c);  // nothing caches the output buffers in this mode
    if (!place_output(rt, c, index)) break;
    Event e;
    e.what = kCbOutputAvailable;
    e.index = index;
    e.info = c.outputs[size_t(index)];
    events.push_back(std::move(e));
  }
  for (size_t i = 0; i < c.inputs.size() && c.pending.size() < kMaxPending; ++i) {
    if (c.inputs[i].owned) continue;
    c.inputs[i].owned = true;
    Event e;
    e.what = kCbInputAvailable;
    e.index = int32_t(i);
    events.push_back(std::move(e));
  }
}

void post(Runtime& rt, Handle thiz, const std::vector<Event>& events) {
  for (const Event& e : events) {
    Handle obj = kNull;
    if (e.what == kCbOutputAvailable) {
      obj = construct(rt, "Landroid/media/MediaCodec$BufferInfo;", "()V", {});
      rt::GlobalRef info(rt, obj);
      rt.call_virtual(obj, "set", "(IIJI)V",
                      {0u, uint32_t(e.info.size), uint32_t(uint64_t(e.info.pts_us)), uint32_t(uint64_t(e.info.pts_us) >> 32),
                       uint32_t(e.info.flags)});
    } else if (e.what == kCbFormatChange) {
      obj = output_format_map(rt, e.format);
    } else if (e.what == kCbError) {
      char text[32];
      std::snprintf(text, sizeof text, "Error %#x", static_cast<unsigned>(kUnknownError));
      obj = construct(rt, "Landroid/media/MediaCodec$CodecException;", "(IILjava/lang/String;)V",
                      {uint32_t(kUnknownError), 0u, rt.new_string_utf8(std::string(text) + ", " + e.error)});
    }
    rt::GlobalRef keep(rt, obj);
    rt.call_virtual(thiz, "postEventFromNative", "(IIILjava/lang/Object;)V",
                    {uint32_t(kEventCallback), uint32_t(e.what), uint32_t(e.index), obj});
  }
}

Handle element(Runtime& rt, Handle array, uint32_t i) {
  uint32_t h = 0;
  std::memcpy(&h, rt.array(array, "Object[]").data.data() + size_t(i) * 4, 4);
  return Handle(h);
}

bool same_type(const std::string& a, const char* b) {
  size_t n = std::strlen(b);
  if (a.size() != n) return false;
  for (size_t i = 0; i < n; ++i) {
    char x = a[i], y = b[i];
    if (x >= 'A' && x <= 'Z') x = char(x - 'A' + 'a');
    if (y >= 'A' && y <= 'Z') y = char(y - 'A' + 'a');
    if (x != y) return false;
  }
  return true;
}

// The configuration a MediaFormat's keys give (MediaCodec.configure's arrays).
Configuration read_format(Runtime& rt, Handle keys, Handle values, const char* mime) {
  Configuration c;
  c.config.mime = mime;
  if (keys == kNull || values == kNull) return c;
  uint32_t n = std::min(rt.array(keys, "String[]").length, rt.array(values, "Object[]").length);
  for (uint32_t i = 0; i < n; ++i) {
    Handle key = element(rt, keys, i);
    Handle value = element(rt, values, i);
    if (key == kNull || value == kNull) continue;
    std::string k = rt.string_utf8(key);
    char type = 0;
    uint64_t bits = 0;
    bool boxed = unbox(rt, value, type, bits);
    int32_t number = boxed && (type == 'I' || type == 'J') ? int32_t(bits) : 0;
    if (k == "sample-rate") c.config.sample_rate = number;
    else if (k == "channel-count") c.config.channels = number;
    else if (k == "is-adts") c.config.adts = number != 0;
    else if (k == "width") c.config.width = number;
    else if (k == "height") c.config.height = number;
    else if (k == "color-format") c.config.color_format = number;
    else if (k == "max-input-size") c.max_input_size = number;
    else if (k == "csd-0" || k == "csd-1") {
      if (rt.instance_of(value, rt.find_class("Ljava/nio/ByteBuffer;"))) {
        (k == "csd-0" ? c.config.csd0 : c.config.csd1) = byte_buffer_bytes(rt, value);
      }
    }
  }
  return c;
}

void release(Runtime& rt, Handle thiz) {
  int64_t old = swap_context(rt, thiz, 0);
  if (auto c = codecs().get(old)) {
    stop_codec(rt, *c);
  }
  if (old != 0) codecs().remove(old);
}

const media::CodecDescription* find_codec(const std::string& name, bool name_is_type, bool encoder) {
  if (encoder) return nullptr;  // decoders only
  for (const auto& d : media::codec_descriptions()) {
    bool match = name_is_type ? same_type(name, d.mime) : (name == d.name || name == d.alias);
    if (match && media::decoder_available(d.mime)) return &d;
  }
  return nullptr;
}

// --- MediaCodecList -----------------------------------------------------------------------------

// The codecs whose decoder works here, in the list's order.
std::vector<const media::CodecDescription*> available_codecs() {
  std::vector<const media::CodecDescription*> out;
  for (const auto& d : media::codec_descriptions()) {
    if (media::decoder_available(d.mime)) out.push_back(&d);
  }
  return out;
}

const media::CodecDescription& codec_at(Runtime& rt, int32_t index) {
  auto list = available_codecs();
  if (index < 0 || size_t(index) >= list.size()) rt.throw_new("Ljava/lang/IllegalArgumentException;");
  return *list[size_t(index)];
}

// MediaCodecInfo.CodecCapabilities of a codec, as getCodecCapabilities builds it: its profiles
// and levels, color formats, default format and the details of its XML entry
// (media_codecs_google_c2_audio.xml, media_codecs_google_c2_video.xml), read by
// CodecCapsLegacyImpl, AudioCapabilities and VideoCapabilities.
Handle capabilities(Runtime& rt, const media::CodecDescription& d) {
  bool audio = std::strncmp(d.mime, "audio/", 6) == 0;
  struct Level {
    int32_t profile, level;
  };
  // AACObjectLC, AACObjectHE, AACObjectHE_PS (what the Media Foundation decoder decodes); the
  // H.264 profiles of C2SoftAvcDec up to AVCLevel51, the Media Foundation decoder's limit.
  std::vector<Level> levels = audio ? std::vector<Level>{{2, 0}, {5, 0}, {29, 0}}
                                    : std::vector<Level>{{0x10000, 0x8000}, {1, 0x8000}, {2, 0x8000}, {0x80000, 0x8000}, {8, 0x8000}};
  const char* level_class = "Landroid/media/MediaCodecInfo$CodecProfileLevel;";
  Handle level_array = rt.new_array("[Landroid/media/MediaCodecInfo$CodecProfileLevel;", int32_t(levels.size()));
  rt::GlobalRef keep_levels(rt, level_array);
  for (size_t i = 0; i < levels.size(); ++i) {
    Handle l = construct(rt, level_class, "()V", {});
    set_int_field(rt, l, "profile", levels[i].profile);
    set_int_field(rt, l, "level", levels[i].level);
    std::memcpy(rt.array(level_array, "CodecProfileLevel[]").data.data() + i * 4, &l, 4);
  }
  std::vector<int32_t> colors;
  if (!audio) colors = {media::kColorYUV420Flexible, media::kColorYUV420Planar, media::kColorYUV420SemiPlanar};
  Handle color_array = rt.new_array("[I", int32_t(colors.size()));
  rt::GlobalRef keep_colors(rt, color_array);
  if (!colors.empty()) std::memcpy(rt.array(color_array, "int[]").data.data(), colors.data(), colors.size() * 4);
  Handle defaults = new_map(rt);
  rt::GlobalRef keep_defaults(rt, defaults);
  put_string(rt, defaults, "mime", d.mime);
  Handle details = new_map(rt);
  rt::GlobalRef keep_details(rt, details);
  put_string(rt, details, "mime", d.mime);
  if (audio) {
    put_string(rt, details, "max-channel-count", "8");
    put_string(rt, details, "sample-rate-ranges", "7350,8000,11025,12000,16000,22050,24000,32000,44100,48000");
    put_string(rt, details, "bitrate-range", "8000-960000");
  } else {
    put_string(rt, details, "alignment", "2x2");
    put_string(rt, details, "block-size", "16x16");
    put_string(rt, details, "size-range", "2x2-4080x4080");
    put_string(rt, details, "block-count-range", "1-32768");
    put_string(rt, details, "blocks-per-second-range", "1-1966080");
    put_string(rt, details, "bitrate-range", "1-48000000");
  }
  Handle impl = construct(rt, "Landroid/media/MediaCodecInfo$CodecCapabilities$CodecCapsLegacyImpl;",
                          "([Landroid/media/MediaCodecInfo$CodecProfileLevel;[IZLjava/util/Map;Ljava/util/Map;)V",
                          {level_array, color_array, 0u, defaults, details});
  rt::GlobalRef keep_impl(rt, impl);
  return construct(rt, "Landroid/media/MediaCodecInfo$CodecCapabilities;",
                   "(Landroid/media/MediaCodecInfo$CodecCapabilities$CodecCapsIntf;)V", {impl});
}

}  // namespace

void register_framework_media_codec(rt::NativeRegistry& r) {
  const char* mc = "Landroid/media/MediaCodec;";
  // android_media_MediaCodec.cpp's native_init looks up its JNI fields and methods: nothing to do.
  r.bind(mc, "native_init", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  // JMediaCodec's constructor: MediaCodec::CreateByType or CreateByComponentName. A type or name
  // without codec here is NAME_NOT_FOUND, thrown as IllegalArgumentException.
  r.bind(mc, "native_setup", "(Ljava/lang/String;ZZII)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(1) == kNull) rt.throw_new("Ljava/lang/NullPointerException;", "No codec name specified");
    std::string name = rt.string_utf8(a.h(1));
    const media::CodecDescription* d = find_codec(name, a.z(2), a.z(3));
    if (!d) {
      rt.throw_new("Ljava/lang/IllegalArgumentException;",
                   "Failed to initialize " + name + ", error 0xfffffffe (NAME_NOT_FOUND)");
    }
    auto c = std::make_shared<Codec>();
    c->description = d;
    int64_t old = swap_context(rt, a.h(0), codecs().add(std::move(c)));
    if (old != 0) codecs().remove(old);
    return 0;
  }, rt::ApiStatus::kPartial, "décodeurs AAC et H.264 sur Media Foundation ; pas d'encodeur");
  r.bind(mc, "native_release", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    release(rt, a.h(0));
    return 0;
  });
  r.bind(mc, "native_finalize", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    release(rt, a.h(0));
    return 0;
  });
  r.bind(mc, "native_setCallback", "(Landroid/media/MediaCodec$Callback;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    c->async = a.h(1) != kNull;
    return 0;
  });
  r.bind(mc, "native_configure",
         "([Ljava/lang/String;[Ljava/lang/Object;Landroid/view/Surface;Landroid/media/MediaCrypto;Landroid/os/IHwBinder;I)V",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    int32_t flags = a.i32(6);
    if (flags & kConfigureEncode) rt.throw_new("Ljava/lang/IllegalArgumentException;", "le codec est un décodeur");
    if (flags & kConfigureBlockModel) {
      rt.throw_new("Ljava/lang/IllegalArgumentException;", "[AnyAndroid] CONFIGURE_FLAG_USE_BLOCK_MODEL non pris en charge");
    }
    if (a.h(4) != kNull || a.h(5) != kNull) {
      rt.throw_new("Ljava/lang/IllegalArgumentException;", "[AnyAndroid] MediaCrypto et désembrouillage non pris en charge");
    }
    Configuration format = read_format(rt, a.h(1), a.h(2), c->description->mime);
    if (c->state != State::kInitialized) rt.throw_new("Ljava/lang/IllegalStateException;");
    c->config = std::move(format.config);
    // C2SoftAacDec's 8 KiB input buffers; for C2SoftAvcDec, at least the 2 MiB of its
    // kMinInputBufferSize. An application's max-input-size is honoured when larger.
    bool video = c->config.mime.rfind("video/", 0) == 0;
    c->max_input_size = std::max(video ? int32_t(2 << 20) : int32_t(8192), format.max_input_size);
    c->surface = a.h(3) != kNull;
    std::string error;
    c->decoder = media::Decoder::create(c->config, &error);
    if (!c->decoder) throw_codec_exception(rt, kUnknownError, error);
    c->output_format = c->decoder->initial_format();
    c->state = State::kConfigured;
    return 0;
  }, rt::ApiStatus::kPartial, "mode ByteBuffer ; une Surface ne montre pas les images");
  // MediaCodec::start: the input and output buffers (CCodecBufferChannel's arrays); after a
  // flush in asynchronous mode, resumes and hands out the input buffers again.
  r.bind(mc, "native_start", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    std::vector<Event> events;
    {
      if (c->state == State::kConfigured) {
        bool video = c->config.mime.rfind("video/", 0) == 0;
        uint64_t in = uint64_t(c->max_input_size);
        uint64_t out = video ? std::max<uint64_t>(uint64_t(std::max(c->config.width, 16)) * std::max(c->config.height, 16) * 3 / 2, 4096)
                             : 2048u * 8 * 2;  // 2048 samples (HE-AAC) of up to 8 channels
        c->inputs.assign(kInputBuffers, Buffer{});
        c->outputs.assign(kOutputBuffers, Buffer{});
        for (Buffer& b : c->inputs) allocate(rt, b, in);
        for (Buffer& b : c->outputs) allocate(rt, b, out);
        c->output_capacity = out;
        c->state = State::kStarted;
      } else if (c->state == State::kFlushed) {
        c->state = State::kStarted;
      } else {
        rt.throw_new("Ljava/lang/IllegalStateException;");
      }
      async_progress(rt, *c, events);
    }
    post(rt, a.h(0), events);
    return 0;
  });
  r.bind(mc, "native_stop", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    stop_codec(rt, *c);
    return 0;
  });
  // MediaCodec::reset: released and set up again, back to the initialized state.
  r.bind(mc, "native_reset", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    stop_codec(rt, *c);
    c->async = false;
    return 0;
  });
  // MediaCodec::flush: every buffer back to the codec, the decoded ones dropped; in
  // asynchronous mode the codec waits for start().
  r.bind(mc, "native_flush", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    if (c->state != State::kStarted && c->state != State::kFlushed) rt.throw_new("Ljava/lang/IllegalStateException;");
    if (c->decoder) c->decoder->flush();
    c->pending.clear();
    for (Buffer& b : c->inputs) b.owned = false;
    for (Buffer& b : c->outputs) {
      b.owned = false;
      if (b.regrow) allocate(rt, b, c->output_capacity);
    }
    c->error.clear();
    if (c->async) c->state = State::kFlushed;
    return 0;
  });
  r.bind(mc, "native_dequeueInputBuffer", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    if (c->state != State::kStarted || c->async) rt.throw_new("Ljava/lang/IllegalStateException;");
    if (!c->error.empty()) throw_codec_exception(rt, kUnknownError, c->error);
    if (c->pending.size() >= kMaxPending) return rt::ret_int(kTryAgainLater);
    for (size_t i = 0; i < c->inputs.size(); ++i) {
      if (c->inputs[i].owned) continue;
      c->inputs[i].owned = true;
      return rt::ret_int(int32_t(i));
    }
    return rt::ret_int(kTryAgainLater);
  });
  // MediaCodec::queueInputBuffer: the bytes go to the decoder at once.
  r.bind(mc, "native_queueInputBuffer", "(IIIJI)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    int32_t index = a.i32(1), offset = a.i32(2), size = a.i32(3), flags = a.i32(6);
    int64_t pts = a.i64(4);
    std::vector<Event> events;
    {
      if (c->state != State::kStarted) rt.throw_new("Ljava/lang/IllegalStateException;");
      if (index < 0 || size_t(index) >= c->inputs.size() || !c->inputs[size_t(index)].owned) {
        throw_codec_exception(rt, kEacces, "le tampon d'entrée " + std::to_string(index) + " n'est pas à l'application");
      }
      Buffer& b = c->inputs[size_t(index)];
      if (offset < 0 || size < 0 || uint64_t(offset) + uint64_t(size) > b.capacity) {
        throw_codec_exception(rt, kEinval, "décalage ou taille hors du tampon d'entrée");
      }
      std::vector<uint8_t> bytes(static_cast<size_t>(size));
      if (size > 0) std::memcpy(bytes.data(), native_span(rt, b.address + offset, uint64_t(size)).data(), size_t(size));
      b.owned = false;
      if (c->error.empty()) {
        std::string error;
        if (!c->decoder->queue(bytes, pts, uint32_t(flags), c->pending, &error)) {
          c->error = error.empty() ? "erreur de décodage" : error;
          if (c->async) {
            Event e;
            e.what = kCbError;
            e.error = c->error;
            events.push_back(std::move(e));
          }
        }
      }
      if (c->error.empty()) async_progress(rt, *c, events);
    }
    post(rt, a.h(0), events);
    return 0;
  });
  // MediaCodec::dequeueOutputBuffer: INFO_OUTPUT_BUFFERS_CHANGED, then a format change before the
  // buffers it applies to, then the decoded buffers (the end of the stream last).
  r.bind(mc, "native_dequeueOutputBuffer", "(Landroid/media/MediaCodec$BufferInfo;J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    Buffer info;
    int32_t index = kTryAgainLater;
    {
      if (c->state != State::kStarted || c->async) rt.throw_new("Ljava/lang/IllegalStateException;");
      if (!c->error.empty()) throw_codec_exception(rt, kUnknownError, c->error);
      if (!c->pending.empty() && c->pending.front().format_change) {
        c->output_format = c->pending.front().format;
        c->pending.pop_front();
        return rt::ret_int(kOutputFormatChanged);
      }
      if (c->pending.empty()) return rt::ret_int(kTryAgainLater);
      // Buffers grown for the next output: the application learns it before it reads them.
      if (grow_outputs(rt, *c)) return rt::ret_int(kOutputBuffersChanged);
      if (!place_output(rt, *c, index)) return rt::ret_int(kTryAgainLater);
      info = c->outputs[size_t(index)];
    }
    rt.call_virtual(a.h(1), "set", "(IIJI)V",
                    {0u, uint32_t(info.size), uint32_t(uint64_t(info.pts_us)), uint32_t(uint64_t(info.pts_us) >> 32),
                     uint32_t(info.flags)});
    return rt::ret_int(index);
  });
  r.bind(mc, "releaseOutputBuffer", "(IZZJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    int32_t index = a.i32(1);
    std::vector<Event> events;
    {
      if (c->state != State::kStarted && c->state != State::kFlushed) rt.throw_new("Ljava/lang/IllegalStateException;");
      if (index < 0 || size_t(index) >= c->outputs.size() || !c->outputs[size_t(index)].owned) {
        throw_codec_exception(rt, kEacces, "le tampon de sortie " + std::to_string(index) + " n'est pas à l'application");
      }
      Buffer& b = c->outputs[size_t(index)];
      b.owned = false;
      if (b.regrow) allocate(rt, b, c->output_capacity);
      async_progress(rt, *c, events);
    }
    post(rt, a.h(0), events);
    return 0;
  });
  // JMediaCodec::getBuffer: the buffer of a dequeued index (null for an output to a surface).
  r.bind(mc, "getBuffer", "(ZI)Ljava/nio/ByteBuffer;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    bool input = a.z(1);
    int32_t index = a.i32(2);
    Buffer b;
    {
      if (c->state != State::kStarted && c->state != State::kFlushed) rt.throw_new("Ljava/lang/IllegalStateException;");
      if (!input && c->surface) return rt::ret_obj(kNull);
      const auto& list = input ? c->inputs : c->outputs;
      if (index < 0 || size_t(index) >= list.size() || !list[size_t(index)].owned) {
        rt.throw_new("Ljava/lang/IllegalStateException;");
      }
      b = list[size_t(index)];
    }
    if (input) return rt::ret_obj(byte_buffer(rt, b.address, b.capacity, false, 0, int32_t(b.capacity)));
    return rt::ret_obj(byte_buffer(rt, b.address, b.capacity, true, 0, b.size));
  });
  // JMediaCodec::getBuffers (getInputBuffers, getOutputBuffers): every buffer, cleared.
  r.bind(mc, "getBuffers", "(Z)[Ljava/nio/ByteBuffer;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    bool input = a.z(1);
    std::vector<Buffer> list;
    {
      if (c->state != State::kStarted && c->state != State::kFlushed) rt.throw_new("Ljava/lang/IllegalStateException;");
      if (!input && c->surface) return rt::ret_obj(kNull);
      list = input ? c->inputs : c->outputs;
    }
    Handle array = rt.new_array("[Ljava/nio/ByteBuffer;", int32_t(list.size()));
    rt::GlobalRef keep(rt, array);
    for (size_t i = 0; i < list.size(); ++i) {
      uint32_t h = byte_buffer(rt, list[i].address, list[i].capacity, !input, 0, int32_t(list[i].capacity));
      std::memcpy(rt.array(array, "ByteBuffer[]").data.data() + i * 4, &h, 4);
    }
    return rt::ret_obj(array);
  });
  r.bind(mc, "getImage", "(ZI)Landroid/media/Image;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    codec_of(rt, a.h(0));
    return rt::ret_obj(kNull);
  }, rt::ApiStatus::kPartial, "pas d'Image : getOutputBuffer seulement");
  r.bind(mc, "getFormatNative", "(Z)Ljava/util/Map;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    Configuration input;
    media::OutputFormat output;
    {
      if (c->state == State::kInitialized) rt.throw_new("Ljava/lang/IllegalStateException;");
      input.config = c->config;
      input.max_input_size = c->max_input_size;
      output = c->output_format;
    }
    return rt::ret_obj(a.z(1) ? input_format_map(rt, input) : output_format_map(rt, output));
  });
  r.bind(mc, "getOutputFormatNative", "(I)Ljava/util/Map;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    int32_t index = a.i32(1);
    media::OutputFormat format;
    {
      if (c->state != State::kStarted || index < 0 || size_t(index) >= c->outputs.size() || !c->outputs[size_t(index)].owned) {
        rt.throw_new("Ljava/lang/IllegalStateException;");
      }
      format = c->outputs[size_t(index)].format;
    }
    return rt::ret_obj(output_format_map(rt, format));
  });
  r.bind(mc, "getCanonicalName", "()Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    return rt::ret_obj(rt.new_string_utf8(c->description->name));
  });
  // The JNI builds it from the codec's own MediaCodecInfo; null lets MediaCodec.getCodecInfo
  // take it from MediaCodecList, which holds the same description.
  r.bind(mc, "getOwnCodecInfo", "()Landroid/media/MediaCodecInfo;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    codec_of(rt, a.h(0));
    return rt::ret_obj(kNull);
  });
  // Parameters of a running codec (operating rate, sync requests...): nothing a software
  // decoder here acts on.
  r.bind(mc, "setParameters", "([Ljava/lang/String;[Ljava/lang/Object;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    codec_of(rt, a.h(0));
    return 0;
  });
  r.bind(mc, "setVideoScalingMode", "(I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    codec_of(rt, a.h(0));
    return 0;
  });
  r.bind(mc, "native_setSurface", "(Landroid/view/Surface;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    if (!c->surface) rt.throw_new("Ljava/lang/IllegalArgumentException;", "codec configuré sans surface");
    return 0;
  }, rt::ApiStatus::kPartial, "les images ne sont pas affichées");
  r.bind(mc, "native_enableOnFrameRenderedListener", "(Z)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    codec_of(rt, a.h(0));
    return 0;
  });
  r.bind(mc, "native_getMetrics", "()Landroid/os/PersistableBundle;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    codec_of(rt, a.h(0));
    return rt::ret_obj(construct(rt, "Landroid/os/PersistableBundle;", "()V", {}));
  });

  // --- MediaCodecList (android_media_MediaCodecList.cpp) ------------------------------------
  const char* list = "Landroid/media/MediaCodecList;";
  r.bind(list, "native_init", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(list, "native_getCodecCount", "()I", [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_int(int32_t(available_codecs().size()));
  }, rt::ApiStatus::kPartial, "décodeurs AAC et H.264 quand Media Foundation les a");
  r.bind(list, "getCodecName", "(I)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_obj(rt.new_string_utf8(codec_at(rt, a.i32(0)).name));
  });
  r.bind(list, "getCanonicalName", "(I)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_obj(rt.new_string_utf8(codec_at(rt, a.i32(0)).name));
  });
  // MediaCodecInfo's FLAG_IS_SOFTWARE_ONLY, as Codec2InfoBuilder marks the c2.android codecs.
  r.bind(list, "getAttributes", "(I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    codec_at(rt, a.i32(0));
    return rt::ret_int(4);
  });
  r.bind(list, "getSecurityModel", "(I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    codec_at(rt, a.i32(0));
    return rt::ret_int(0);  // SECURITY_MODEL_SANDBOXED
  });
  r.bind(list, "getSupportedTypes", "(I)[Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_obj(string_array(rt, {codec_at(rt, a.i32(0)).mime}));
  });
  r.bind(list, "findCodecByName", "(Ljava/lang/String;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(0) == kNull) rt.throw_new("Ljava/lang/IllegalArgumentException;");
    std::string name = rt.string_utf8(a.h(0));
    const auto& codecs = available_codecs();
    for (size_t i = 0; i < codecs.size(); ++i) {
      if (name == codecs[i]->name || name == codecs[i]->alias) return rt::ret_int(int32_t(i));
    }
    return rt::ret_int(-1);
  });
  r.bind(list, "getCodecCapabilities", "(ILjava/lang/String;)Landroid/media/MediaCodecInfo$CodecCapabilities;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const media::CodecDescription& d = codec_at(rt, a.i32(0));
    if (a.h(1) == kNull || !same_type(rt.string_utf8(a.h(1)), d.mime)) {
      rt.throw_new("Ljava/lang/IllegalArgumentException;");
    }
    return rt::ret_obj(capabilities(rt, d));
  });
  // MediaCodecList::getGlobalSettings: no global setting of the codec list.
  r.bind(list, "native_getGlobalSettings", "()Ljava/util/Map;", [](Runtime& rt, NativeArgs&) -> uint64_t {
    return rt::ret_obj(new_map(rt));
  });
}

}  // namespace aa::bridge
