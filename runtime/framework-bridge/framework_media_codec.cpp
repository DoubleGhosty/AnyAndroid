// android.media.MediaCodec and MediaCodecList natives (android_media_MediaCodec.cpp and
// android_media_MediaCodecList.cpp of android-17.0.0_r1) over the decoders of media_codec_mf.h
// and the encoders of media_encoder.h:
// what libstagefright's MediaCodec does with a software codec in ByteBuffer mode.
//
// - MediaCodecList lists c2.android.aac.decoder and c2.android.avc.decoder when Media Foundation
//   has their decoders, the others of codec_descriptions always, with the limits of media_codecs_google_c2_*.xml (CodecCapsLegacyImpl built from them,
//   as the JNI's getCodecCapabilities does): findDecoderForFormat finds them.
// - MediaCodec: native_setup by type or by name (or the OMX alias), configure, start, stop, flush,
//   reset, release; input and output buffers in native memory (direct ByteBuffers: getBuffer,
//   getBuffers), dequeueInputBuffer, queueInputBuffer, dequeueOutputBuffer (with
//   INFO_OUTPUT_FORMAT_CHANGED before the first output, INFO_OUTPUT_BUFFERS_CHANGED when the
//   output buffers grow), releaseOutputBuffer, getFormatNative; the asynchronous mode
//   (setCallback: onInputBufferAvailable, onOutputBufferAvailable, onOutputFormatChanged,
//   onError posted to the codec's EventHandler, as JMediaCodec::handleCallback does).
//   What each state allows is MediaCodec.cpp's (frameworks/av, android-17.0.0_r1).
//   Decoding happens in queueInputBuffer, on the caller's thread; a decoding error is sticky,
//   thrown as MediaCodec.CodecException by the next dequeue (or reported by onError).
//
// - Output to a Surface (video_output.h): releaseOutputBuffer(render) and (renderTimestampNs) show
//   the picture on a thread of its own; the buffer comes back to the codec once it is shown, and a
//   synchronous dequeueOutputBuffer waits for that. setOutputSurface, setVideoScalingMode,
//   KEY_ROTATION, KEY_ALLOW_FRAME_DROP, the colour keys, onFrameRendered.
//
// - getOutputImage: the picture of an output buffer, its three planes in the buffer itself (MediaImage2).
//
// - The encoders of media_encoder.h (AMR NB, AAC, H.264, HEVC), under the same conduct: configure's demands and
//   refusals are CCodec's, getInputImage gives the planes of an input buffer, setParameters takes the bitrate
//   and the demand of a key frame. An encoder's input surface (video_input.h: createInputSurface,
//   createPersistentInputSurface, setInputSurface, signalEndOfInputStream) feeds it from a thread of its own.
//
// Not done: the block model (LinearBlock), MediaCrypto and tunneling.
//
// Handle table: 0x113A (one entry per codec, in MediaCodec.mNativeContext).
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/clock.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/egl_core.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/media_bridge.h"
#include "framework-bridge/media_codec_mf.h"
#include "framework-bridge/media_encoder.h"
#include "framework-bridge/native_memory.h"
#include "framework-bridge/video_input.h"
#include "framework-bridge/video_output.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

constexpr int32_t kTryAgainLater = -1, kOutputFormatChanged = -2, kOutputBuffersChanged = -3;
// MediaCodec.EVENT_CALLBACK and its CB_* codes.
constexpr int32_t kEventCallback = 1, kCbInputAvailable = 1, kCbOutputAvailable = 2, kCbError = 3, kCbFormatChange = 4;
constexpr int32_t kEventFrameRendered = 3;  // MediaCodec.EVENT_FRAME_RENDERED
// utils/Errors.h and MediaErrors.h, as CodecException.getErrorCode reports them.
constexpr int32_t kUnknownError = int32_t(0x80000000u), kEacces = -13, kEinval = -22;
constexpr int32_t kConfigureEncode = 1, kConfigureBlockModel = 2, kConfigureDetachedSurface = 8;
constexpr int32_t kScaleToFitWithCropping = 2;  // MediaCodec.VIDEO_SCALING_MODE_*
// Buffers of a codec (CCodec's input and output arrays) and the decoded buffers waiting for an
// output buffer beyond which no input buffer is handed out.
constexpr size_t kInputBuffers = 4, kOutputBuffers = 4, kMaxPending = 4;
// The encoded buffers nobody has taken beyond which the input surface waits.
constexpr size_t kMaxSurfacePending = 8;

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
  // With a Surface: the picture instead of bytes in memory, and whether it is on its way there.
  std::vector<uint8_t> picture;
  bool showing = false;
};

// The natives run with the GIL held and call no Java code while they change a codec (Java
// calls come before, or after with copies), so the GIL alone serialises them: a lock of the
// codec's own would deadlock with a thread that waits for it with the GIL while a Java call
// of its holder hands the GIL over at a safepoint. Only the decoding itself runs without the GIL
// (Decoding): meanwhile the decoder is that thread's, and who needs it waits (wait_idle).
struct Codec {
  const media::CodecDescription* description = nullptr;
  State state = State::kInitialized;
  bool async = false;
  std::shared_ptr<VideoOutput> output;  // configured with a Surface
  int32_t color_format = 0;             // with one: the application's
  VideoColors colors;
  int32_t rotation = 0;
  bool tell_rendered = false;           // setOnFrameRenderedListener
  std::unique_ptr<rt::GlobalRef> java;  // a WeakReference to the MediaCodec
  uint64_t run = 0;                     // changes when the buffers go: a picture of before does not count
  std::mutex news_lock;                 // of `news`, which only changes with the GIL held as well
  std::condition_variable news_here;
  uint64_t news = 0;                    // buffers that came back from the Surface, access units decoded
  bool decoding = false;                // a thread is in the decoder, without the GIL
  media::CodecConfig config;
  int32_t max_input_size = 0;
  std::unique_ptr<media::Decoder> decoder;
  std::vector<Buffer> inputs, outputs;
  uint64_t output_capacity = 0;
  std::deque<media::DecodedBuffer> pending;
  media::OutputFormat output_format;
  std::string error;  // sticky decoding error
  // An encoder: what it was configured with, and `decoder` as one.
  media::EncoderConfig encoding;
  media::EncoderRequest request;
  media::Encoder* encoder = nullptr;
  std::shared_ptr<VideoInput> input;  // its input surface
  bool input_persists = false;        // one of createPersistentInputSurface: another codec may have it next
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

// MediaCodec.PersistentSurface.mPersistentObject: a reference of the Surface's native object.
int64_t persistent_surface(Runtime& rt, Handle surface) {
  rt::Object& o = rt.nonnull(surface, "surface");
  rt::Field* f = field_or_throw(rt, o.klass, "mPersistentObject", "J");
  return int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32));
}

int64_t swap_persistent(Runtime& rt, Handle surface, int64_t v) {
  const int64_t old = persistent_surface(rt, surface);
  rt::Object& o = *rt.object(surface);
  rt::Field* f = field_or_throw(rt, o.klass, "mPersistentObject", "J");
  o.fields.at(f->slot) = uint32_t(uint64_t(v));
  o.fields.at(f->slot + 1) = uint32_t(uint64_t(v) >> 32);
  return old;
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

void put_crop(Runtime& rt, Handle map, int32_t width, int32_t height) {
  put_int(rt, map, "crop-left", 0);
  put_int(rt, map, "crop-top", 0);
  put_int(rt, map, "crop-right", width - 1);
  put_int(rt, map, "crop-bottom", height - 1);
}

// The keys CCodec reports for a decoder's output (KEY_MIME, sample rate and channels with
// KEY_PCM_ENCODING; picture size, stride, slice height, color format, crop,
// rotation, there whatever its value).
Handle output_format_map(Runtime& rt, const media::OutputFormat& f) {
  if (!f.encoded_mime.empty()) {
    const Handle encoded = format_map(rt, media::encoded_format(f));
    rt::GlobalRef keep(rt, encoded);
    if (!f.audio) put_crop(rt, encoded, f.width, f.height);
    return encoded;
  }
  Handle map = new_map(rt);
  rt::GlobalRef keep(rt, map);
  if (f.audio) {
    put_string(rt, map, "mime", "audio/raw");
    put_int(rt, map, "sample-rate", f.sample_rate);
    put_int(rt, map, "channel-count", f.channels);
    put_int(rt, map, "pcm-encoding", f.pcm_encoding);
    if (f.encoder_delay) put_int(rt, map, "encoder-delay", *f.encoder_delay);
    if (f.encoder_padding) put_int(rt, map, "encoder-padding", *f.encoder_padding);
  } else {
    put_string(rt, map, "mime", "video/raw");
    put_int(rt, map, "width", f.width);
    put_int(rt, map, "height", f.height);
    put_int(rt, map, "stride", f.stride);
    put_int(rt, map, "slice-height", f.slice_height);
    put_int(rt, map, "color-format", f.color_format);
    put_crop(rt, map, f.width, f.height);
    if (f.color_standard) put_int(rt, map, "color-standard", f.color_standard);
    if (f.color_range) put_int(rt, map, "color-range", f.color_range);
    if (f.color_transfer) put_int(rt, map, "color-transfer", f.color_transfer);
    put_int(rt, map, "rotation-degrees", f.rotation);
  }
  return map;
}

struct Configuration {
  media::CodecConfig config;
  int32_t max_input_size = 0;
  VideoOutput::Options output;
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

}  // namespace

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

namespace {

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

// MediaCodec::getBufferAndFormat: a buffer the application has, by its index.
Buffer dequeued(Runtime& rt, const Codec& c, bool input, int32_t index) {
  const auto& list = input ? c.inputs : c.outputs;
  if ((c.state != State::kStarted && c.state != State::kFlushed) || index < 0 || size_t(index) >= list.size() || !list[size_t(index)].owned) {
    rt.throw_new("Ljava/lang/IllegalStateException;");
  }
  return list[size_t(index)];
}

// The MediaCodec.MediaImage of an output picture, or of an encoder's input buffer, to be written: the buffer,
// and where the planes lie (MediaImage2, VideoAPI.h).
Handle media_image(Runtime& rt, const Buffer& b, bool input) {
  constexpr int32_t kTypeYuv = 1;
  const media::OutputFormat& f = b.format;
  const bool semi_planar = media::semi_planar(f.color_format);
  const int32_t luma = f.stride * f.slice_height, step = semi_planar ? 2 : 1, row = (f.stride + 1) / 2 * step;
  const int32_t info[] = {kTypeYuv, 3, f.width, f.height, 8, 8,
                          0, 1, f.stride, 1, 1,         // Y: offset, pixel and row strides, subsampling
                          luma, step, row, 2, 2,        // Cb
                          semi_planar ? luma + 1 : luma + row * ((f.slice_height + 1) / 2), step, row, 2, 2};  // Cr
  constexpr int32_t kInfoSize = 104;  // sizeof(MediaImage2): a fourth plane, left at zero
  static_assert(sizeof info + 5 * sizeof(int32_t) == kInfoSize);
  const Handle bytes = rt.new_array("[B", kInfoSize);
  rt::GlobalRef keep_bytes(rt, bytes);
  std::memcpy(rt.array(bytes, "byte[]").data.data(), info, sizeof info);
  const Handle info_buffer = Handle(rt.call_static("Ljava/nio/ByteBuffer;", "wrap", "([B)Ljava/nio/ByteBuffer;", {bytes}));
  rt::GlobalRef keep_info(rt, info_buffer);
  const Handle order = Handle(rt.call_static("Ljava/nio/ByteOrder;", "nativeOrder", "()Ljava/nio/ByteOrder;"));
  rt.call_virtual(info_buffer, "order", "(Ljava/nio/ByteOrder;)Ljava/nio/ByteBuffer;", {order});
  const Handle buffer = byte_buffer(rt, b.address, b.capacity, !input, 0, input ? int32_t(b.capacity) : b.size);
  rt::GlobalRef keep_buffer(rt, buffer);
  const Handle crop = construct(rt, "Landroid/graphics/Rect;", "(IIII)V", {0, 0, uint32_t(f.width), uint32_t(f.height)});
  rt::GlobalRef keep_crop(rt, crop);
  const uint64_t time = uint64_t(b.pts_us * 1000);
  return construct(rt, "Landroid/media/MediaCodec$MediaImage;",
                   "(Ljava/nio/ByteBuffer;Ljava/nio/ByteBuffer;ZJIILandroid/graphics/Rect;)V",
                   {buffer, info_buffer, input ? 0u : 1u, uint32_t(time), uint32_t(time >> 32), 0, 0, crop});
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

// A buffer came back from the Surface, or none will, or the decoder is free: wakes who waits.
void wake(Codec& c) {
  {
    std::lock_guard<std::mutex> guard(c.news_lock);
    ++c.news;
  }
  c.news_here.notify_all();
}

// Without the GIL, until the next wake, at most `nanos`.
void wait_news(Runtime& rt, Codec& c, int64_t nanos) {
  const uint64_t seen = c.news;
  rt.run_blocking([&] {
    std::unique_lock<std::mutex> guard(c.news_lock);
    c.news_here.wait_for(guard, std::chrono::nanoseconds(nanos), [&] { return c.news != seen; });
  });
}

// Until no thread is in the decoder. The codec may have changed meanwhile.
void wait_idle(Runtime& rt, Codec& c) {
  while (c.decoding) wait_news(rt, c, 1'000'000'000);
}

// This thread is in the decoder.
struct Decoding {
  explicit Decoding(Codec& codec) : c(codec) { c.decoding = true; }
  ~Decoding() {
    c.decoding = false;
    wake(c);
  }
  Decoding(const Decoding&) = delete;
  Decoding& operator=(const Decoding&) = delete;
  Codec& c;
};

void stop_codec(Runtime& rt, Codec& c) {
  wait_idle(rt, c);
  ++c.run;
  c.output.reset();
  if (auto input = std::exchange(c.input, nullptr)) {
    // A surface of createInputSurface goes with this run, a persistent one waits for its next codec.
    if (c.input_persists) {
      input->stop();
    } else {
      input->close();
    }
  }
  wake(c);
  free_buffers(rt, c.inputs);
  free_buffers(rt, c.outputs);
  c.encoder = nullptr;
  c.decoder.reset();
  c.pending.clear();
  c.error.clear();
  c.async = false;  // setState forgets the callback: setCallback is for one run
  c.state = State::kInitialized;
}

media::OutputFormat reported(const Codec& c, const media::OutputFormat& f) {
  if (c.encoder) return buffer_format(f, c.colors);  // the application's colours, or its input surface's
  media::OutputFormat out = c.output ? surface_format(f, c.color_format, c.colors) : buffer_format(f, c.colors);
  out.rotation = c.rotation;
  return out;
}

// Something for the Java side, done once the codec's state is settled.
struct Event {
  int32_t what = 0;  // CB_*, or 0: a picture was shown
  int32_t index = 0;
  Buffer info;
  media::OutputFormat format;
  std::string error;
  int64_t shown_at = 0;
};

// Larger output buffers when the next decoded buffer does not fit (a picture bigger than the
// configured size): those the application holds are reallocated when it releases them.
bool grow_outputs(Runtime& rt, Codec& c) {
  if (c.output) return false;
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
    if (b.owned || b.showing || (!c.output && b.capacity < next.data.size())) continue;
    b.size = int32_t(next.data.size());
    if (c.output) {
      b.size = next.data.empty() ? 0 : 1;  // DummyContainerBuffer
      b.picture = std::move(c.pending.front().data);
    } else if (!next.data.empty()) {
      std::memcpy(native_span(rt, b.address, next.data.size(), true).data(), next.data.data(), next.data.size());
    }
    b.owned = true;
    b.pts_us = next.pts_us;
    b.flags = int32_t(next.flags | (next.eos ? media::kFlagEndOfStream : 0));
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
      e.format = reported(c, c.output_format);
      events.push_back(std::move(e));
      continue;
    }
    int32_t index = 0;
    grow_outputs(rt, c);  // nothing caches the output buffers in this mode
    if (!place_output(rt, c, index)) break;
    Event e;
    e.what = kCbOutputAvailable;
    e.index = index;
    const Buffer& b = c.outputs[size_t(index)];
    e.info.size = b.size, e.info.pts_us = b.pts_us, e.info.flags = b.flags;
    events.push_back(std::move(e));
  }
  if (c.input) {
    wake(c);  // it waits for room
    return;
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

void put_long(Runtime& rt, Handle map, const char* key, int64_t v) { put(rt, map, key, box(rt, 'J', uint64_t(v))); }

void post(Runtime& rt, Handle thiz, const std::vector<Event>& events) {
  for (const Event& e : events) {
    Handle obj = kNull;
    if (e.what == 0) {
      // handleFrameRenderedNotification: the picture's time, and System.nanoTime when it was shown.
      obj = new_map(rt);
      rt::GlobalRef keep(rt, obj);
      put_long(rt, obj, "0-media-time-us", e.info.pts_us);
      put_long(rt, obj, "0-system-nano", e.shown_at);
      rt.call_virtual(thiz, "postEventFromNative", "(IIILjava/lang/Object;)V", {uint32_t(kEventFrameRendered), 0u, 0u, obj});
      continue;
    }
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

// As post, from a thread that is not Java's: to the codec's MediaCodec, if it is still there.
void post_to_java(Runtime& rt, const Codec& c, const std::vector<Event>& events) {
  if (events.empty() || !c.java) return;
  rt::GlobalRef thiz(rt, Handle(rt.call_virtual(c.java->get(), "get", "()Ljava/lang/Object;")));
  if (thiz.get() != kNull) post(rt, thiz.get(), events);
}

// An input buffer through the decoder or the encoder, without the GIL, and what comes of it.
void feed(Runtime& rt, Codec& c, const std::vector<uint8_t>& bytes, int64_t pts_us, uint32_t flags, std::vector<Event>& events) {
  std::string error;
  std::deque<media::DecodedBuffer> decoded;
  bool ok = false;
  {
    Decoding here(c);
    rt.run_blocking([&] { ok = c.decoder->queue(bytes, pts_us, flags, decoded, &error); });
  }
  std::move(decoded.begin(), decoded.end(), std::back_inserter(c.pending));
  if (!ok) {
    c.error = error.empty() ? "erreur de décodage" : error;
    if (c.async) {
      Event e;
      e.what = kCbError;
      e.error = c.error;
      events.push_back(std::move(e));
    }
  }
  if (c.error.empty()) async_progress(rt, c, events);
}

// On the input surface's thread: a picture for the encoder, once it has room, or the end of the stream.
void surface_picture(Runtime& rt, const std::weak_ptr<Codec>& codec, uint64_t run, const std::vector<uint8_t>& picture,
                     int64_t time_us, bool end) {
  Runtime::Scope scope(rt, "VideoInput");
  auto c = codec.lock();
  const auto gone = [&] { return !c || c->run != run || !c->error.empty(); };
  while (!gone() && (c->decoding || c->state != State::kStarted || c->pending.size() >= kMaxSurfacePending)) {
    wait_news(rt, *c, 1'000'000'000);
  }
  if (gone()) return;
  std::vector<Event> events;
  feed(rt, *c, picture, time_us, end ? media::kFlagEndOfStream : 0, events);
  post_to_java(rt, *c, events);
}

// On the output's thread: a picture left the codec's hands, shown or not (-1).
void picture_done(Runtime& rt, const std::weak_ptr<Codec>& codec, uint64_t run, int32_t index, int64_t pts_us,
                  int64_t shown_at) {
  Runtime::Scope scope(rt, "VideoOutput");
  auto c = codec.lock();
  if (!c || c->run != run) return;
  c->outputs[size_t(index)].showing = false;
  wake(*c);
  std::vector<Event> events;
  if (shown_at >= 0 && c->tell_rendered && c->state == State::kStarted) {
    Event e;
    e.info.pts_us = pts_us;
    e.shown_at = shown_at;
    events.push_back(std::move(e));
  }
  async_progress(rt, *c, events);
  post_to_java(rt, *c, events);
}

// Waits until a buffer comes back from the Surface or from the decoder, at most until `timeout_us`
// microseconds after `start` (negative: without limit); false when it is over or none will come.
bool wait_output(Runtime& rt, Codec& c, int64_t start, int64_t timeout_us) {
  if (!c.decoding && !c.input && std::none_of(c.outputs.begin(), c.outputs.end(), [](const Buffer& b) { return b.showing; })) return false;
  constexpr int64_t kLongest = int64_t(3600) * 1000 * 1000;
  int64_t left = 1'000'000'000;  // without limit: looks again every second
  if (timeout_us >= 0) left = start + std::min(timeout_us, kLongest) * 1000 - clock::monotonic_nanos();
  if (left <= 0) return false;
  wait_news(rt, c, left);
  return true;
}

// android_view_Surface_getSurface, for configure and setOutputSurface: never 0.
int64_t surface_of(Runtime& rt, Handle surface) {
  rt::Object& o = rt.nonnull(surface, "Surface");
  rt::Field* f = field_or_throw(rt, o.klass, "mNativeObject", "J");
  const auto native = int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32));
  if (!native) rt.throw_new("Ljava/lang/IllegalArgumentException;", "The surface has been released");
  return native;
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
    if (k == "encoder-delay" && type == 'I') c.config.encoder_delay = number;
    if (k == "encoder-padding" && type == 'I') c.config.encoder_padding = number;
    if (k == "sample-rate") c.config.sample_rate = number;
    else if (k == "channel-count") c.config.channels = number;
    else if (k == "pcm-encoding") c.config.pcm_encoding = number;
    else if (k == "is-adts") c.config.adts = number != 0;
    else if (k == "width") c.config.width = number;
    else if (k == "height") c.config.height = number;
    else if (k == "color-format") c.config.color_format = number;
    else if (k == "max-input-size") c.max_input_size = number;
    else if (k == "rotation-degrees") c.output.rotation = number;
    else if (k == "allow-frame-drop") c.output.may_drop = number != 0;
    else if (k == "color-standard") c.output.colors.standard = number;
    else if (k == "color-range") c.output.colors.range = number;
    else if (k == "color-transfer") c.output.colors.transfer = number;
    else if (k == "csd-0" || k == "csd-1" || k == "csd-2") {
      if (rt.instance_of(value, rt.find_class("Ljava/nio/ByteBuffer;"))) {
        (k == "csd-0" ? c.config.csd0 : k == "csd-1" ? c.config.csd1 : c.config.csd2) = byte_buffer_bytes(rt, value);
      }
    }
  }
  return c;
}

// The numbers among a MediaFormat's or a Bundle's values.
media::EncoderRequest read_numbers(Runtime& rt, Handle keys, Handle values) {
  media::EncoderRequest out;
  if (keys == kNull || values == kNull) return out;
  const uint32_t n = std::min(rt.array(keys, "String[]").length, rt.array(values, "Object[]").length);
  for (uint32_t i = 0; i < n; ++i) {
    const Handle key = element(rt, keys, i), value = element(rt, values, i);
    char type = 0;
    uint64_t bits = 0;
    if (key == kNull || value == kNull || !unbox(rt, value, type, bits)) continue;
    double number = 0;
    if (type == 'I') number = int32_t(bits);
    else if (type == 'J') number = double(int64_t(bits));
    else if (type == 'F') number = double(std::bit_cast<float>(uint32_t(bits)));
    else if (type == 'D') number = std::bit_cast<double>(bits);
    else continue;
    if (std::isnan(number)) number = 0;
    out.numbers[rt.string_utf8(key)] = number;
  }
  return out;
}

// CCodec::setupInputSurface: the encoder's size and colours to the surface it takes its pictures from.
void attach_input(Codec& c, std::shared_ptr<VideoInput> input, bool persists) {
  if (auto before = std::exchange(c.input, nullptr); before && before != input) before->close();
  c.colors = with_default_colors(c.colors, c.encoding.width, c.encoding.height);
  c.input = std::move(input);
  c.input_persists = persists;
  c.encoder->take_nv12();
  c.input->configure(video_input_options(c.encoding, c.request));
}

// MediaCodec's setInputSurface and createInputSurface are for a configured encoder of pictures.
void check_input_surface(Runtime& rt, const Codec& c) {
  if (c.state != State::kConfigured) {
    rt.throw_new("Ljava/lang/IllegalStateException;", "setInputSurface() is valid only at Configured state");
  }
  if (!c.encoder || c.encoding.width <= 0) rt.throw_new("Ljava/lang/IllegalStateException;", "le codec ne prend pas ses images d'une surface");
}

void release(Runtime& rt, Handle thiz) {
  int64_t old = swap_context(rt, thiz, 0);
  if (auto c = codecs().get(old)) {
    stop_codec(rt, *c);
  }
  if (old != 0) codecs().remove(old);
}

const media::CodecDescription* find_codec(const std::string& name, bool name_is_type, bool encoder) {
  if (!name_is_type || !encoder) {
    for (const auto& d : media::codec_descriptions()) {
      bool match = name_is_type ? same_type(name, d.mime) : media::named(d, name);
      if (match && media::decoder_available(d.mime)) return &d;
    }
  }
  if (!name_is_type || encoder) {
    for (const auto& d : media::encoder_descriptions()) {
      bool match = name_is_type ? same_type(name, d.mime) : media::named(d, name);
      if (match && media::encoder_available(d.mime)) return &d;
    }
  }
  return nullptr;
}

// --- MediaCodecList -----------------------------------------------------------------------------

// The codecs that work here, in the list's order.
std::vector<const media::CodecDescription*> available_codecs() {
  std::vector<const media::CodecDescription*> out;
  for (const auto& d : media::codec_descriptions()) {
    if (media::decoder_available(d.mime)) out.push_back(&d);
  }
  for (const auto& d : media::encoder_descriptions()) {
    if (media::encoder_available(d.mime)) out.push_back(&d);
  }
  return out;
}

const media::CodecDescription& codec_at(Runtime& rt, int32_t index) {
  auto list = available_codecs();
  if (index < 0 || size_t(index) >= list.size()) rt.throw_new("Ljava/lang/IllegalArgumentException;");
  return *list[size_t(index)];
}

struct ProfileLevel {
  int32_t profile, level;  // MediaCodecInfo.CodecProfileLevel
};

// What a video decoder takes: Codec2InfoBuilder's profiles and levels, from what the component
// declares, and the limits of its XML entry (media_codecs_google_c2_video.xml, for a CPU that is not slow).
struct VideoLimits {
  std::vector<ProfileLevel> levels;
  const char *alignment, *block, *size, *blocks, *blocks_per_second, *bitrate;  // null: the entry does not say
};

const VideoLimits& video_limits(const char* mime) {
  // C2SoftAvcDec's profiles up to AVCLevel51, the Media Foundation decoder's limit.
  static const VideoLimits avc = {{{0x10000, 0x8000}, {1, 0x8000}, {2, 0x8000}, {0x80000, 0x8000}, {8, 0x8000}},
                                  "2x2", "16x16", "2x2-4080x4080", "1-32768", "1-1966080", "1-48000000"};
  // Main and MainStill, HEVCHighTierLevel52.
  static const VideoLimits hevc = {{{1, 0x80000}, {4, 0x80000}}, "2x2", "8x8", "2x2-4096x4096", "1-196608", "1-2000000", "1-10000000"};
  // VP8ProfileMain, VP8Level_Version0.
  static const VideoLimits vp8 = {{{1, 1}}, "1x1", "16x16", "2x2-2048x2048", "1-16384", "1-1000000", "1-40000000"};
  // VP9Profile0, 2, 2HDR and 2HDR10Plus, VP9Level5.
  static const VideoLimits vp9 = {{{1, 0x100}, {4, 0x100}, {0x1000, 0x100}, {0x4000, 0x100}},
                                  "1x1", "16x16", "2x2-2048x2048", "1-16384", "1-500000", "1-40000000"};
  // AV1ProfileMain8, Main10HDR10, Main10HDR10Plus and Main10, AV1Level53.
  static const VideoLimits av1 = {{{1, 0x8000}, {0x1000, 0x8000}, {0x2000, 0x8000}, {2, 0x8000}},
                                  "1x1", "16x16", "2x2-2048x2048", "1-8192", "1-245760", "1-40000000"};
  // MPEG4ProfileSimple, MPEG4Level6. These two as codecs_sw.xml limits them (the list of the module
  // com.android.media.swcodec): media_codecs_google_c2_video.xml keeps MPEG-4 at 352x288.
  static const VideoLimits mpeg4 = {{{1, 0x100}}, "2x2", nullptr, "2x2-1920x1920", "1-14400", "1-432000", "1-40000000"};
  // H263ProfileBaseline and ISWV2, H263Level45 and Level40.
  static const VideoLimits h263 = {{{1, 0x10}, {1, 8}, {8, 0x10}, {8, 8}}, "2x2", nullptr, "2x2-352x288", nullptr, nullptr, "1-384000"};
  const std::string_view name = mime;
  return name == "video/hevc"            ? hevc
         : name == "video/x-vnd.on2.vp8" ? vp8
         : name == "video/x-vnd.on2.vp9" ? vp9
         : name == "video/av01"          ? av1
         : name == "video/mp4v-es"       ? mpeg4
         : name == "video/3gpp"          ? h263
                                         : avc;
}

std::string range_text(int32_t low, int32_t high) { return std::to_string(low) + "-" + std::to_string(high); }

// The details of an encoder: its XML entry's, within what the encoder of this PC takes.
void put_encoder_details(Runtime& rt, Handle details, const media::CodecDescription& d) {
  const std::string mime = d.mime;
  const media::EncoderLimits& limits = media::encoder_limits(mime);
  put_string(rt, details, "bitrate-range", range_text(limits.min_bitrate, limits.max_bitrate));
  if (mime.rfind("audio/", 0) == 0) {
    std::string rates;
    for (int32_t rate : limits.sample_rates) rates += (rates.empty() ? "" : ",") + std::to_string(rate);
    // AudioCapabilities knows a largest count, and takes every one below it for good.
    int32_t channels = 0;
    while (std::find(limits.channel_counts.begin(), limits.channel_counts.end(), channels + 1) != limits.channel_counts.end()) ++channels;
    put_string(rt, details, "max-channel-count", std::to_string(channels));
    put_string(rt, details, "sample-rate-ranges", rates);
    if (mime == "audio/3gpp") put_string(rt, details, "feature-bitrate-modes", "CBR");
    return;
  }
  const bool hevc = mime == "video/hevc";
  put_string(rt, details, "alignment", "2x2");
  put_string(rt, details, "block-size", hevc ? "8x8" : "16x16");
  put_string(rt, details, "size-range", std::to_string(limits.min_width) + "x" + std::to_string(limits.min_height) + "-" +
                                            std::to_string(limits.max_width) + "x" + std::to_string(limits.max_height));
  put_string(rt, details, "block-count-range", hevc ? "1-4096" : "1-8192");
  put_string(rt, details, "blocks-per-second-range", hevc ? "1-122880" : "1-245760");
  put_string(rt, details, "feature-bitrate-modes", "VBR,CBR");
}

// MediaCodecInfo.CodecCapabilities of a codec, as getCodecCapabilities builds it: its profiles
// and levels, color formats, default format and the details of its XML entry
// (media_codecs_google_c2_audio.xml, media_codecs_google_c2_video.xml), read by
// CodecCapsLegacyImpl, AudioCapabilities and VideoCapabilities.
Handle capabilities(Runtime& rt, const media::CodecDescription& d) {
  bool audio = std::strncmp(d.mime, "audio/", 6) == 0, mp3 = std::strcmp(d.mime, "audio/mpeg") == 0,
       raw = std::strcmp(d.mime, "audio/raw") == 0, vorbis = std::strcmp(d.mime, "audio/vorbis") == 0,
       flac = std::strcmp(d.mime, "audio/flac") == 0, opus = std::strcmp(d.mime, "audio/opus") == 0,
       amr_nb = std::strcmp(d.mime, "audio/3gpp") == 0, amr_wb = std::strcmp(d.mime, "audio/amr-wb") == 0;
  // AACObjectLC, AACObjectHE, AACObjectHE_PS (what the Media Foundation decoder decodes).
  // AMR, FLAC, MP3, Opus, raw and Vorbis have none. The other video decoders: video_limits.
  const VideoLimits* video = audio ? nullptr : &video_limits(d.mime);
  const bool encoder = media::is_encoder(d);
  std::vector<ProfileLevel> levels;
  if (encoder && audio) {
    if (!amr_nb) levels = {{2, 0}};  // AACObjectLC
  }
  // Main, HEVCMainTierLevel51; C2SoftAvcEnc's profiles, AVCLevel41.
  else if (encoder && std::strcmp(d.mime, "video/hevc") == 0) levels = {{1, 0x10000}};
  else if (encoder) levels = {{0x10000, 0x1000}, {1, 0x1000}, {2, 0x1000}};
  else
  if (video) levels = video->levels;
  else if (std::strcmp(d.mime, "audio/mp4a-latm") == 0) levels = {{2, 0}, {5, 0}, {29, 0}};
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
  if (!audio && encoder) {
    colors.insert(colors.end(), {media::kColorYUV420PackedPlanar, media::kColorYUV420PackedSemiPlanar, media::kColorSurface});
  }
  Handle color_array = rt.new_array("[I", int32_t(colors.size()));
  rt::GlobalRef keep_colors(rt, color_array);
  if (!colors.empty()) std::memcpy(rt.array(color_array, "int[]").data.data(), colors.data(), colors.size() * 4);
  Handle defaults = new_map(rt);
  rt::GlobalRef keep_defaults(rt, defaults);
  put_string(rt, defaults, "mime", d.mime);
  Handle details = new_map(rt);
  rt::GlobalRef keep_details(rt, details);
  put_string(rt, details, "mime", d.mime);
  if (encoder) {
    put_encoder_details(rt, details, d);
  } else if (amr_nb || amr_wb) {
    put_string(rt, details, "max-channel-count", "1");
    put_string(rt, details, "sample-rate-ranges", amr_wb ? "16000" : "8000");
    put_string(rt, details, "bitrate-range", amr_wb ? "6600-23850" : "4750-12200");
  } else if (flac) {
    put_string(rt, details, "max-channel-count", "8");
    put_string(rt, details, "sample-rate-ranges", "1-655350");
    put_string(rt, details, "bitrate-range", "1-21000000");
  } else if (mp3) {
    put_string(rt, details, "max-channel-count", "2");
    put_string(rt, details, "sample-rate-ranges", "8000,11025,12000,16000,22050,24000,32000,44100,48000");
    put_string(rt, details, "bitrate-range", "8000-320000");
  } else if (opus) {
    put_string(rt, details, "max-channel-count", "8");
    put_string(rt, details, "sample-rate-ranges", "48000");
    put_string(rt, details, "bitrate-range", "6000-510000");
  } else if (raw) {
    put_string(rt, details, "max-channel-count", "12");
    put_string(rt, details, "sample-rate-ranges", "8000-192000");
    put_string(rt, details, "bitrate-range", "1-10000000");
  } else if (vorbis) {
    put_string(rt, details, "max-channel-count", "8");
    put_string(rt, details, "sample-rate-ranges", "8000-96000");
    put_string(rt, details, "bitrate-range", "32000-500000");
  } else if (audio) {
    put_string(rt, details, "max-channel-count", "8");
    put_string(rt, details, "sample-rate-ranges", "7350,8000,11025,12000,16000,22050,24000,32000,44100,48000");
    put_string(rt, details, "bitrate-range", "8000-960000");
  } else {
    put_string(rt, details, "alignment", video->alignment);
    if (video->block) put_string(rt, details, "block-size", video->block);
    put_string(rt, details, "size-range", video->size);
    if (video->blocks) put_string(rt, details, "block-count-range", video->blocks);
    if (video->blocks_per_second) put_string(rt, details, "blocks-per-second-range", video->blocks_per_second);
    put_string(rt, details, "bitrate-range", video->bitrate);
  }
  Handle impl = construct(rt, "Landroid/media/MediaCodecInfo$CodecCapabilities$CodecCapsLegacyImpl;",
                          "([Landroid/media/MediaCodecInfo$CodecProfileLevel;[IZLjava/util/Map;Ljava/util/Map;)V",
                          {level_array, color_array, encoder ? 1u : 0u, defaults, details});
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
    c->java = std::make_unique<rt::GlobalRef>(rt, construct(rt, "Ljava/lang/ref/WeakReference;", "(Ljava/lang/Object;)V", {a.h(0)}));
    int64_t old = swap_context(rt, a.h(0), codecs().add(std::move(c)));
    if (old != 0) codecs().remove(old);
    return 0;
  }, rt::ApiStatus::kPartial, "décodeurs AMR, FLAC, MP3, Opus, PCM, Vorbis, VP8, VP9, AV1, HEVC, MPEG-4 et H.263, et AAC et H.264 sur Media Foundation ; encodeurs AMR NB, et AAC LC, H.264 et HEVC de Media Foundation");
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
    if (c->state == State::kStarted || c->state == State::kFlushed) rt.throw_new("Ljava/lang/IllegalStateException;");
    c->async = a.h(1) != kNull;
    return 0;
  });
  r.bind(mc, "native_configure",
         "([Ljava/lang/String;[Ljava/lang/Object;Landroid/view/Surface;Landroid/media/MediaCrypto;Landroid/os/IHwBinder;I)V",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    int32_t flags = a.i32(6);
    if (flags & kConfigureBlockModel) {
      rt.throw_new("Ljava/lang/IllegalArgumentException;", "[AnyAndroid] CONFIGURE_FLAG_USE_BLOCK_MODEL non pris en charge");
    }
    if (a.h(4) != kNull || a.h(5) != kNull) {
      rt.throw_new("Ljava/lang/IllegalArgumentException;", "[AnyAndroid] MediaCrypto et désembrouillage non pris en charge");
    }
    Configuration format = read_format(rt, a.h(1), a.h(2), c->description->mime);
    if (c->state != State::kInitialized) rt.throw_new("Ljava/lang/IllegalStateException;");
    const bool encoder = media::is_encoder(*c->description);
    if (encoder != ((flags & kConfigureEncode) != 0)) {
      throw_codec_exception(rt, kUnknownError, encoder ? "le codec est un encodeur" : "le codec est un décodeur");
    }
    if (encoder) {
      std::string why;
      c->request = read_numbers(rt, a.h(1), a.h(2));
      auto encoding = media::encoder_config(c->description->mime, c->request, &why);
      std::unique_ptr<media::Encoder> made;
      if (encoding) rt.run_blocking([&] { made = media::Encoder::create(*encoding, &why); });
      if (c->state != State::kInitialized) rt.throw_new("Ljava/lang/IllegalStateException;");
      if (!made) rt.throw_new("Ljava/lang/IllegalArgumentException;", why);
      c->encoding = std::move(*encoding);
      c->config = std::move(format.config);
      c->colors = format.output.colors;
      c->rotation = 0;
      c->max_input_size = media::encoder_input_size(c->encoding);
      c->encoder = made.get();
      c->decoder = std::move(made);
      c->output_format = c->decoder->initial_format();
      c->state = State::kConfigured;
      return 0;
    }
    const int64_t surface = a.h(3) != kNull ? surface_of(rt, a.h(3)) : 0;
    const bool shown = surface || (flags & kConfigureDetachedSurface);
    c->config = std::move(format.config);
    c->color_format = c->config.color_format;
    c->colors = format.output.colors;
    c->rotation = format.output.rotation;
    if (shown) c->config.color_format = media::kColorYUV420SemiPlanar;  // the decoder's own, for the Surface
    bool video = c->config.mime.rfind("video/", 0) == 0;
    c->max_input_size = media::input_buffer_size(c->config, format.max_input_size);
    std::string error;
    c->decoder = media::Decoder::create(c->config, &error);
    if (!c->decoder) throw_codec_exception(rt, kUnknownError, error);
    if (shown && video) {
      c->output = VideoOutput::open(rt, surface, format.output);
      if (!c->output) throw_codec_exception(rt, kEinval, "surface sans objet natif");
    }
    c->output_format = c->decoder->initial_format();
    c->state = State::kConfigured;
    return 0;
  }, rt::ApiStatus::kPartial, "ni chiffrement, ni modèle par blocs");
  // MediaCodec::start: the input and output buffers (CCodecBufferChannel's arrays); after a
  // flush in asynchronous mode, resumes and hands out the input buffers again.
  r.bind(mc, "native_start", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    std::vector<Event> events;
    {
      if (c->state == State::kConfigured) {
        bool video = c->config.mime.rfind("video/", 0) == 0;
        uint64_t in = uint64_t(c->max_input_size);
        const uint64_t w = uint64_t(std::max(c->config.width, 16)), h = uint64_t(std::max(c->config.height, 16));
        uint64_t out = video ? std::max<uint64_t>(w * h + (w + 1) / 2 * ((h + 1) / 2) * 2, 4096)
                             : 2048u * 8 * 2;  // 2048 samples (HE-AAC) of up to 8 channels
        if (c->encoder) out = std::max<uint64_t>(out, 64 * 1024);
        c->inputs.assign(kInputBuffers, Buffer{});
        c->outputs.assign(kOutputBuffers, Buffer{});
        if (c->input) c->inputs.clear();
        for (Buffer& b : c->inputs) allocate(rt, b, in);
        if (!c->output) {
          for (Buffer& b : c->outputs) allocate(rt, b, out);
        }
        c->output_capacity = out;
        c->state = State::kStarted;
        if (c->input) {
          c->input->start([&rt, codec = std::weak_ptr<Codec>(c), run = c->run](std::vector<uint8_t> picture, int64_t time_us, bool end) {
            surface_picture(rt, codec, run, picture, time_us, end);
          });
        }
      } else if (c->state == State::kFlushed) {
        c->state = State::kStarted;
        wake(*c);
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
    return 0;
  });
  // MediaCodec::flush: every buffer back to the codec, the decoded ones dropped; in
  // asynchronous mode the codec waits for start().
  r.bind(mc, "native_flush", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    wait_idle(rt, *c);
    if (c->state != State::kStarted && c->state != State::kFlushed) rt.throw_new("Ljava/lang/IllegalStateException;");
    if (!c->error.empty()) throw_codec_exception(rt, kUnknownError, c->error);
    if (c->decoder) c->decoder->flush();
    media::drop_decoded(c->pending);
    for (Buffer& b : c->inputs) b.owned = false;
    for (Buffer& b : c->outputs) {
      b.owned = false;
      b.picture = {};
      if (b.regrow) allocate(rt, b, c->output_capacity);
    }
    wake(*c);
    if (c->async) c->state = State::kFlushed;
    return 0;
  });
  r.bind(mc, "native_dequeueInputBuffer", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    if (c->state != State::kStarted || c->async) rt.throw_new("Ljava/lang/IllegalStateException;");
    if (c->input) rt.throw_new("Ljava/lang/IllegalStateException;", "dequeueInputBuffer can't be used with input surface");
    if (!c->error.empty()) throw_codec_exception(rt, kUnknownError, c->error);
    if (c->pending.size() >= kMaxPending) return rt::ret_int(kTryAgainLater);
    for (size_t i = 0; i < c->inputs.size(); ++i) {
      if (c->inputs[i].owned) continue;
      c->inputs[i].owned = true;
      return rt::ret_int(int32_t(i));
    }
    return rt::ret_int(kTryAgainLater);
  });
  // MediaCodec::queueInputBuffer: the bytes go to the decoder at once, without the GIL.
  r.bind(mc, "native_queueInputBuffer", "(IIIJI)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    wait_idle(rt, *c);
    int32_t index = a.i32(1), offset = a.i32(2), size = a.i32(3), flags = a.i32(6);
    int64_t pts = a.i64(4);
    std::vector<Event> events;
    {
      if (c->state != State::kStarted || !c->error.empty()) rt.throw_new("Ljava/lang/IllegalStateException;");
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
      feed(rt, *c, bytes, pts, uint32_t(flags), events);
    }
    post(rt, a.h(0), events);
    return 0;
  });
  // MediaCodec::dequeueOutputBuffer: INFO_OUTPUT_BUFFERS_CHANGED, then a format change before the
  // buffers it applies to, then the decoded buffers (the end of the stream last).
  r.bind(mc, "native_dequeueOutputBuffer", "(Landroid/media/MediaCodec$BufferInfo;J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    int32_t index = kTryAgainLater;
    const int64_t start = clock::monotonic_nanos(), timeout_us = a.i64(2);
    for (;;) {
      if (c->state != State::kStarted || c->async) rt.throw_new("Ljava/lang/IllegalStateException;");
      if (!c->error.empty()) throw_codec_exception(rt, kUnknownError, c->error);
      if (!c->pending.empty() && c->pending.front().format_change) {
        c->output_format = c->pending.front().format;
        c->pending.pop_front();
        wake(*c);
        return rt::ret_int(kOutputFormatChanged);
      }
      if (c->pending.empty()) {
        if ((!c->decoding && !c->input) || !wait_output(rt, *c, start, timeout_us)) return rt::ret_int(kTryAgainLater);
        continue;
      }
      // Buffers grown for the next output: the application learns it before it reads them.
      if (grow_outputs(rt, *c)) return rt::ret_int(kOutputBuffersChanged);
      if (place_output(rt, *c, index)) break;
      if (!wait_output(rt, *c, start, timeout_us)) return rt::ret_int(kTryAgainLater);
    }
    wake(*c);
    const Buffer& b = c->outputs[size_t(index)];
    const int32_t size = b.size, flags = b.flags;
    const int64_t pts_us = b.pts_us;
    rt.call_virtual(a.h(1), "set", "(IIJI)V",
                    {0u, uint32_t(size), uint32_t(uint64_t(pts_us)), uint32_t(uint64_t(pts_us) >> 32), uint32_t(flags)});
    return rt::ret_int(index);
  });
  r.bind(mc, "releaseOutputBuffer", "(IZZJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    int32_t index = a.i32(1);
    std::vector<Event> events;
    {
      if (c->state != State::kStarted && c->state != State::kFlushed) rt.throw_new("Ljava/lang/IllegalStateException;");
      if (!c->error.empty()) throw_codec_exception(rt, kUnknownError, c->error);
      if (index < 0 || size_t(index) >= c->outputs.size() || !c->outputs[size_t(index)].owned) {
        throw_codec_exception(rt, kEacces, "le tampon de sortie " + std::to_string(index) + " n'est pas à l'application");
      }
      Buffer& b = c->outputs[size_t(index)];
      b.owned = false;
      if (b.regrow) allocate(rt, b, c->output_capacity);
      std::vector<uint8_t> picture = std::exchange(b.picture, {});
      if (c->output && a.z(2) && !picture.empty()) {
        // MediaCodec::onReleaseOutputBuffer: without a time of its own, the picture's media time.
        b.showing = true;
        c->output->show(std::move(picture), b.format, a.z(3) ? a.i64(4) : b.pts_us * 1000,
                        [&rt, codec = std::weak_ptr<Codec>(c), run = c->run, index, pts_us = b.pts_us](int64_t shown_at) {
                          picture_done(rt, codec, run, index, pts_us, shown_at);
                        });
      }
      async_progress(rt, *c, events);
    }
    post(rt, a.h(0), events);
    return 0;
  });
  // JMediaCodec::getBuffer: the buffer of a dequeued index (null for an output to a surface).
  r.bind(mc, "getBuffer", "(ZI)Ljava/nio/ByteBuffer;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    const bool input = a.z(1);
    const Buffer b = dequeued(rt, *c, input, a.i32(2));
    if (!input && c->output) return rt::ret_obj(kNull);
    if (input) return rt::ret_obj(byte_buffer(rt, b.address, b.capacity, false, 0, int32_t(b.capacity)));
    return rt::ret_obj(byte_buffer(rt, b.address, b.capacity, true, 0, b.size));
  });
  // JMediaCodec::getBuffers (getInputBuffers, getOutputBuffers): every buffer, cleared.
  r.bind(mc, "getBuffers", "(Z)[Ljava/nio/ByteBuffer;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    bool input = a.z(1);
    std::vector<Buffer> list;
    {
      const bool executing = c->state == State::kStarted || c->state == State::kFlushed;
      if (!executing || c->async) rt.throw_new("Ljava/lang/IllegalStateException;");
      if (!c->error.empty()) throw_codec_exception(rt, kUnknownError, c->error);
      if (!input && c->output) return rt::ret_obj(kNull);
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
  // JMediaCodec::getImage: null for a buffer that holds no picture (sound, a decoder's input, an output to a surface).
  r.bind(mc, "getImage", "(ZI)Landroid/media/Image;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    const Buffer b = dequeued(rt, *c, a.z(1), a.i32(2));
    if (a.z(1)) {
      if (!c->encoder || c->encoding.width <= 0) return rt::ret_obj(kNull);
      Buffer picture;
      picture.address = b.address, picture.capacity = b.capacity;
      media::OutputFormat& f = picture.format;
      f.width = f.stride = c->encoding.width, f.height = f.slice_height = c->encoding.height;
      f.color_format = c->encoding.color_format;
      return rt::ret_obj(media_image(rt, picture, true));
    }
    if (c->output || c->encoder || b.format.audio || b.size <= 0) return rt::ret_obj(kNull);
    return rt::ret_obj(media_image(rt, b, false));
  });
  r.bind(mc, "getFormatNative", "(Z)Ljava/util/Map;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    Configuration input;
    media::OutputFormat output;
    if (c->encoder && c->error.empty() && a.z(1)) {
      media::EncoderConfig raw = c->encoding;
      raw.color_standard = c->colors.standard, raw.color_range = c->colors.range, raw.color_transfer = c->colors.transfer;
      const Handle map = format_map(rt, media::raw_format(raw));
      rt::GlobalRef keep(rt, map);
      if (raw.width > 0) put_crop(rt, map, raw.width, raw.height);
      return rt::ret_obj(map);
    }
    {
      if (c->state == State::kInitialized) rt.throw_new("Ljava/lang/IllegalStateException;");
      if (!c->error.empty()) throw_codec_exception(rt, kUnknownError, c->error);
      input.config = c->config;
      input.max_input_size = c->max_input_size;
      output = reported(*c, c->output_format);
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
      format = reported(*c, c->outputs[size_t(index)].format);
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
  // Parameters of a running codec: nothing a decoder here acts on; an encoder's bitrate and key frames, and its
  // input surface's (CCodec::signalSetParameters, which ignores "bitrate").
  r.bind(mc, "setParameters", "([Ljava/lang/String;[Ljava/lang/Object;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    const media::EncoderRequest request = read_numbers(rt, a.h(1), a.h(2));
    wait_idle(rt, *c);
    if (c->encoder) set_encoder_parameters(*c->encoder, c->input.get(), request);
    return 0;
  });
  r.bind(mc, "createInputSurface", "()Landroid/view/Surface;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    check_input_surface(rt, *c);
    auto input = VideoInput::create();
    const auto native = uint64_t(consumer_surface(input));
    attach_input(*c, std::move(input), false);
    return rt::ret_obj(construct(rt, "Landroid/view/Surface;", "(J)V", {uint32_t(native), uint32_t(native >> 32)}));
  });
  // A PersistentSurface has a reference of the Surface as any Surface, and one more in mPersistentObject, which stands for
  // the consumer's side.
  r.bind(mc, "native_createPersistentInputSurface", "()Landroid/media/MediaCodec$PersistentSurface;", [](Runtime& rt, NativeArgs&) -> uint64_t {
    const int64_t native = consumer_surface(VideoInput::create());
    const Handle surface = construct(rt, "Landroid/media/MediaCodec$PersistentSurface;", "()V", {});
    rt::GlobalRef keep(rt, surface);
    rt.call_virtual(surface, "setNativeObjectLocked", "(J)V", {uint32_t(uint64_t(native)), uint32_t(uint64_t(native) >> 32)});
    retain_native_surface(native);
    swap_persistent(rt, surface, native);
    return rt::ret_obj(surface);
  });
  r.bind(mc, "native_releasePersistentInputSurface", "(Landroid/view/Surface;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (const int64_t native = swap_persistent(rt, a.h(0), 0)) release_native_surface(native);
    return 0;
  });
  r.bind(mc, "native_setInputSurface", "(Landroid/view/Surface;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    const int64_t native = persistent_surface(rt, a.h(1));
    auto input = native ? std::dynamic_pointer_cast<VideoInput>(native_surface_consumer(native)) : nullptr;
    if (!input) rt.throw_new("Ljava/lang/IllegalArgumentException;", "input surface not valid");
    check_input_surface(rt, *c);
    attach_input(*c, std::move(input), true);
    return 0;
  });
  r.bind(mc, "signalEndOfInputStream", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    if (c->state != State::kStarted && c->state != State::kFlushed) {
      rt.throw_new("Ljava/lang/IllegalStateException;", "signalEndOfInputStream() is valid only at Executing states");
    }
    const auto input = c->input;
    if (!input) rt.throw_new("Ljava/lang/IllegalStateException;", "signalEndOfInputStream() called without an input surface set");
    if (!c->error.empty()) throw_codec_exception(rt, kUnknownError, c->error);
    bool first = false;
    rt.run_blocking([&] {
      input->expect_end();
      egl::core_finish_images(*input);
      first = input->signal_end();
    });
    if (!first) rt.throw_new("Ljava/lang/IllegalStateException;", "EOS was already signaled");
    return 0;
  });
  r.bind(mc, "setVideoScalingMode", "(I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (auto c = codec_of(rt, a.h(0)); c->output) c->output->set_crop(a.i32(1) == kScaleToFitWithCropping);
    return 0;
  });
  r.bind(mc, "native_setSurface", "(Landroid/view/Surface;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    const int64_t surface = a.h(1) != kNull ? surface_of(rt, a.h(1)) : 0;
    if (!c->output) {
      rt.throw_new("Ljava/lang/IllegalStateException;", "Cannot set surface if the codec is not configured with a surface already");
    }
    if (!surface) rt.throw_new("Ljava/lang/IllegalArgumentException;", "Unsetting surface is not supported");
    if (!c->output->set_surface(surface)) rt.throw_new("Ljava/lang/IllegalArgumentException;", "surface sans objet natif");
    return 0;
  });
  r.bind(mc, "native_detachOutputSurface", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = codec_of(rt, a.h(0));
    if (!c->output) {
      rt.throw_new("Ljava/lang/IllegalStateException;", "Cannot detach surface if the codec is not configured with a surface already");
    }
    c->output->set_surface(0);
    return 0;
  });
  r.bind(mc, "native_enableOnFrameRenderedListener", "(Z)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    codec_of(rt, a.h(0))->tell_rendered = a.z(1);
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
  }, rt::ApiStatus::kPartial, "décodeurs AMR, FLAC, MP3, Opus, PCM, Vorbis, VP8, VP9, AV1, HEVC, MPEG-4 et H.263, et AAC et H.264 quand Media Foundation les a ; encodeurs AMR NB, et AAC, H.264 et HEVC quand elle les a");
  r.bind(list, "getCodecName", "(I)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_obj(rt.new_string_utf8(codec_at(rt, a.i32(0)).name));
  });
  r.bind(list, "getCanonicalName", "(I)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_obj(rt.new_string_utf8(codec_at(rt, a.i32(0)).name));
  });
  // MediaCodecInfo's FLAG_IS_SOFTWARE_ONLY, as Codec2InfoBuilder marks the c2.android codecs.
  r.bind(list, "getAttributes", "(I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(media::is_encoder(codec_at(rt, a.i32(0))) ? 5 : 4);  // FLAG_IS_ENCODER: 1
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
      if (media::named(*codecs[i], name)) return rt::ret_int(int32_t(i));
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
