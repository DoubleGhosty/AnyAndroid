// libmediandk.so for the application's native code: AMediaFormat, AMediaCodec, AMediaExtractor and
// AMediaDataSource (frameworks/av/media/ndk at android-17.0.0_r1: NdkMediaFormat.cpp,
// NdkMediaCodec.cpp, NdkMediaExtractor.cpp, NdkMediaDataSource.cpp), over the decoders of
// media_codec_mf.h, the encoders of media_encoder.h and the extractors of media_extractor.h that android.media.MediaCodec and
// MediaExtractor use too. Nothing here is Java's: it runs without the runtime's lock, on any
// thread; a file is read through the shims' own functions, as the real library reads it through
// the libc.
//
// - AMediaFormat: AMessage's typed values (a getter only finds a value of its own type), in the
//   order their keys were first set.
// - AMediaCodec: a decoder by type or by name, into its own buffers or, given an ANativeWindow, into
//   its Surface (video_output.h: releaseOutputBuffer, releaseOutputBufferAtTime, setOutputSurface,
//   setOnFrameRenderedCallback); the synchronous calls with their timeouts (another thread may be
//   feeding the codec), and the callbacks of setAsyncNotifyCallback on a thread of the codec's own
//   (the "NDK MediaCodec_looper"). A buffer is
//   decoded in queueInputBuffer, on the caller's thread; a decoding error is answered by every call
//   until the codec is stopped. Stopping also forgets the callbacks (MediaCodec::setState; what each
//   state allows is MediaCodec.cpp's, android-17.0.0_r1).
//   An encoder takes its pictures from its input buffers, or from an ANativeWindow (video_input.h:
//   createInputSurface, createPersistentInputSurface, setInputSurface, signalEndOfInputStream), and the
//   parameters of a running one (AMediaCodec_setParameters: bitrate, key frame).
// - AMediaExtractor: a descriptor's range, a path, or an AMediaDataSource (local ones).
//   Its files and the decoders are those of the Java classes: Ogg, WAV, Vorbis and raw PCM included
//   (tests/unit/test_media_ogg_wav.cpp).
//
// - AMediaMuxer: the MP4 writer of media_muxer.h, on a descriptor of its own.
//
// Not done: AMediaMuxer_append (NULL), WebM and Ogg files, encrypted samples, http sources. AMediaCrypto, AMediaCodecCryptoInfo,
// queueSecureInputBuffer, AMediaDrm, AImage, AImageReader and the codec
// capabilities of Android 15 and later (AMediaCodecStore...) are not exported: a library that
// imports them fails to load, naming them.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "bionic/bionic.h"
#include "dex-engine/jni.h"
#include "elf/elf_loader.h"  // AA_SYSV
#include "framework-bridge/egl_core.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/media_codec_mf.h"
#include "framework-bridge/media_encoder.h"
#include "framework-bridge/media_extractor.h"
#include "framework-bridge/media_muxer.h"
#include "framework-bridge/video_input.h"
#include "framework-bridge/video_output.h"

namespace aa::bridge {

namespace {

// media_status_t (NdkMediaError.h).
constexpr int32_t kOk = 0, kErrorUnknown = -10000, kErrorUnsupported = -10002, kErrorInvalidParameter = -10004,
                  kErrorInvalidOperation = -10005;
// AMediaCodec_dequeueOutputBuffer's answers that are not an index (NdkMediaCodec.h).
constexpr int64_t kTryAgainLater = -1, kOutputFormatChanged = -2;
constexpr uint32_t kConfigureEncode = 1, kConfigureDetachedSurface = 8;
constexpr uint32_t kSampleSync = 1;  // AMEDIAEXTRACTOR_SAMPLE_FLAG_SYNC

template <typename Fn>
void* addr(Fn* fn) {
  return reinterpret_cast<void*>(fn);
}

// A function of the shims.
template <typename Fn>
Fn* shim(const char* name) {
  return reinterpret_cast<Fn*>(bionic::lookup(name));
}

void log_line(int priority, const char* tag, const std::string& message) {
  shim<int AA_SYSV(int, const char*, const char*)>("__android_log_write")(priority, tag, message.c_str());
}
void log_error(const char* tag, const std::string& message) { log_line(6, tag, message); }

// --- AMediaFormat ---------------------------------------------------------------------------------

struct Rect {
  int32_t left, top, right, bottom;
};
using Value = std::variant<int32_t, int64_t, size_t, float, double, Rect, std::string, std::vector<uint8_t>>;

struct MediaFormat {
  std::vector<std::pair<std::string, Value>> entries;
  // What getString gave, each until the next getString of its key; what toString gave.
  std::map<std::string, std::unique_ptr<std::string>> strings;
  std::string debug;

  const Value* find(std::string_view name) const {
    for (const auto& [key, value] : entries) {
      if (key == name) return &value;
    }
    return nullptr;
  }
  template <typename T>
  const T* get(std::string_view name) const {
    const Value* v = find(name);
    return v ? std::get_if<T>(v) : nullptr;
  }
  void set(std::string_view name, Value value) {
    for (auto& [key, old] : entries) {
      if (key != name) continue;
      old = std::move(value);
      return;
    }
    entries.emplace_back(name, std::move(value));
  }
  int32_t int32(std::string_view name) const {
    const int32_t* v = get<int32_t>(name);
    return v ? *v : 0;
  }
};

MediaFormat* AA_SYSV fmt_new() { return new MediaFormat; }
int32_t AA_SYSV fmt_delete(MediaFormat* f) {
  delete f;
  return kOk;
}
void AA_SYSV fmt_clear(MediaFormat* f) {
  if (f) f->entries.clear();
}
int32_t AA_SYSV fmt_copy(MediaFormat* to, MediaFormat* from) {
  if (!to || !from) return kErrorInvalidParameter;
  if (to != from) to->entries = from->entries;
  return kOk;
}

template <typename T>
bool AA_SYSV fmt_get(MediaFormat* f, const char* name, T* out) {
  const T* v = f && name ? f->get<T>(name) : nullptr;
  if (!v) return false;
  *out = *v;
  return true;
}
template <typename T>
void AA_SYSV fmt_set(MediaFormat* f, const char* name, T value) {
  if (f && name) f->set(name, value);
}

bool AA_SYSV fmt_get_rect(MediaFormat* f, const char* name, int32_t* left, int32_t* top, int32_t* right, int32_t* bottom) {
  const Rect* r = f && name ? f->get<Rect>(name) : nullptr;
  if (!r) return false;
  *left = r->left;
  *top = r->top;
  *right = r->right;
  *bottom = r->bottom;
  return true;
}
void AA_SYSV fmt_set_rect(MediaFormat* f, const char* name, int32_t left, int32_t top, int32_t right, int32_t bottom) {
  if (f && name) f->set(name, Rect{left, top, right, bottom});
}

bool AA_SYSV fmt_get_buffer(MediaFormat* f, const char* name, const void** data, size_t* size) {
  const auto* b = f && name ? f->get<std::vector<uint8_t>>(name) : nullptr;
  if (!b) return false;
  *data = b->data();
  *size = b->size();
  return true;
}
void AA_SYSV fmt_set_buffer(MediaFormat* f, const char* name, const void* data, size_t size) {
  if (!f || !name) return;
  const auto* bytes = static_cast<const uint8_t*>(data);
  f->set(name, data ? std::vector<uint8_t>(bytes, bytes + size) : std::vector<uint8_t>(size));
}

bool AA_SYSV fmt_get_string(MediaFormat* f, const char* name, const char** out) {
  const std::string* s = f && name ? f->get<std::string>(name) : nullptr;
  if (!s) return false;
  auto& kept = f->strings[name];
  kept = std::make_unique<std::string>(*s);
  *out = kept->c_str();
  return true;
}
void AA_SYSV fmt_set_string(MediaFormat* f, const char* name, const char* value) {
  if (f && name && value) f->set(name, std::string(value));
}

struct Describe {
  std::string operator()(int32_t v) const { return "int32(" + std::to_string(v) + ")"; }
  std::string operator()(int64_t v) const { return "int64(" + std::to_string(v) + ")"; }
  std::string operator()(size_t v) const { return "size_t(" + std::to_string(v) + ")"; }
  std::string operator()(float v) const { return "float(" + std::to_string(v) + ")"; }  // %f
  std::string operator()(double v) const { return "double(" + std::to_string(v) + ")"; }
  std::string operator()(const Rect& r) const {
    return "Rect(" + std::to_string(r.left) + ", " + std::to_string(r.top) + ", " + std::to_string(r.right) + ", " +
           std::to_string(r.bottom) + ")";
  }
  std::string operator()(const std::string& v) const { return "string(" + v + ")"; }
  std::string operator()(const std::vector<uint8_t>&) const { return "data"; }
};

// The real one's text, with the closing brace nothing opens.
const char* AA_SYSV fmt_to_string(MediaFormat* f) {
  if (!f) return nullptr;
  std::string out;
  for (const auto& [key, value] : f->entries) {
    if (!out.empty()) out += ", ";
    out += key + ": " + std::visit(Describe{}, value);
  }
  f->debug = out + "}";
  return f->debug.c_str();
}

MediaFormat* from_container(const media::Format& format) {
  auto* f = new MediaFormat;
  for (const media::FormatEntry& e : format.entries()) {
    switch (e.value.type) {
      case media::FormatValue::Type::kInt32: f->set(e.key, int32_t(e.value.number)); break;
      case media::FormatValue::Type::kInt64: f->set(e.key, int64_t(e.value.number)); break;
      case media::FormatValue::Type::kString: f->set(e.key, e.value.text); break;
      case media::FormatValue::Type::kBuffer: f->set(e.key, e.value.bytes); break;
    }
  }
  return f;
}

// --- AMediaCodec ----------------------------------------------------------------------------------

// As CCodec's arrays, and as framework_media_codec.cpp: no input buffer is handed out while this
// many decoded buffers wait for an output one.
constexpr size_t kInputBuffers = 4, kOutputBuffers = 4, kMaxPending = 4;
constexpr size_t kMaxSurfacePending = 8;  // beyond it, the input surface waits

struct Codec;
struct BufferInfo {  // AMediaCodecBufferInfo
  int32_t offset;
  int32_t size;
  int64_t presentation_time_us;
  uint32_t flags;
};
using FrameRendered = void(AA_SYSV*)(Codec*, void* userdata, int64_t media_time_us, int64_t system_nano);
struct AsyncCallback {  // AMediaCodecOnAsyncNotifyCallback, passed by value
  void(AA_SYSV* input_available)(Codec*, void* userdata, int32_t index);
  void(AA_SYSV* output_available)(Codec*, void* userdata, int32_t index, BufferInfo* info);
  void(AA_SYSV* format_changed)(Codec*, void* userdata, MediaFormat* format);
  void(AA_SYSV* error)(Codec*, void* userdata, int32_t error, int32_t action_code, const char* detail);
};

// What outlives a codec: a picture on its way to a window comes back to it through this.
struct Alive {
  std::mutex lock;  // taken before the codec's
  Codec* codec = nullptr;
};

struct Codec {
  enum class State { kInitialized, kConfigured, kStarted, kFlushed };
  struct Slot {
    std::vector<uint8_t> data;
    bool owned = false;    // by the application
    bool showing = false;  // on its way to the window
    media::DecodedBuffer decoded;  // output: its bytes, time and end of stream
    media::OutputFormat format;
  };

  const media::CodecDescription* description = nullptr;
  std::mutex lock;
  std::condition_variable changed;
  State state = State::kInitialized;
  media::CodecConfig config;
  int32_t max_input_size = 0;
  std::unique_ptr<media::Decoder> decoder;
  bool decoding = false;  // a thread is in the decoder, without the lock: who needs it waits (wait_idle)
  std::vector<Slot> inputs, outputs;
  std::deque<media::DecodedBuffer> pending;
  media::OutputFormat output_format;
  bool failed = false;  // kFlagStickyError: a decoding error, until the codec is stopped

  // Configured with a window (video_output.h).
  std::shared_ptr<VideoOutput> output;
  int32_t color_format = 0;  // the application's
  VideoColors colors;
  int32_t rotation = 0;
  uint64_t run = 0;  // changes when the buffers go: a picture of before does not count
  std::shared_ptr<Alive> alive = std::make_shared<Alive>();

  // An encoder: `decoder` as one, what it was configured with, and its input surface.
  media::Encoder* encoder = nullptr;
  media::EncoderConfig encoding;
  media::EncoderRequest request;
  std::shared_ptr<VideoInput> input;
  bool input_persists = false;    // of createPersistentInputSurface: another codec may have it next
  bool in_input_surface = false;  // its thread is in surface_picture
  FrameRendered rendered = nullptr;  // on the codec's own thread too
  void* rendered_userdata = nullptr;

  // Asynchronous mode: the callbacks to make, in order, on the codec's own thread; those still
  // waiting no longer count after a stop or a flush (drop_events).
  bool async = false;
  AsyncCallback callback{};
  void* userdata = nullptr;
  std::deque<std::function<void()>> events;
  bool in_callback = false, quit = false;
  int64_t looper = 0;  // its pthread_t: a thread of the shims, as the callbacks are native code
  std::thread::id looper_id;
};

MediaFormat* output_format(const media::OutputFormat& o) {
  if (!o.encoded_mime.empty()) {
    MediaFormat* encoded = from_container(media::encoded_format(o));
    if (!o.audio) encoded->set("crop", Rect{0, 0, o.width - 1, o.height - 1});
    return encoded;
  }
  auto* f = new MediaFormat;
  f->set("mime", std::string(o.audio ? "audio/raw" : "video/raw"));
  if (o.audio) {
    f->set("sample-rate", o.sample_rate);
    f->set("channel-count", o.channels);
    f->set("pcm-encoding", o.pcm_encoding);
    if (o.encoder_delay) f->set("encoder-delay", *o.encoder_delay);
    if (o.encoder_padding) f->set("encoder-padding", *o.encoder_padding);
  } else {
    f->set("width", o.width);
    f->set("height", o.height);
    f->set("stride", o.stride);
    f->set("slice-height", o.slice_height);
    f->set("color-format", o.color_format);
    f->set("crop", Rect{0, 0, o.width - 1, o.height - 1});
    if (o.color_standard) f->set("color-standard", o.color_standard);
    if (o.color_range) f->set("color-range", o.color_range);
    if (o.color_transfer) f->set("color-transfer", o.color_transfer);
    f->set("rotation-degrees", o.rotation);
  }
  return f;
}
media::OutputFormat reported(const Codec& c, const media::OutputFormat& o) {
  if (c.encoder) return buffer_format(o, c.colors);
  media::OutputFormat out = c.output ? surface_format(o, c.color_format, c.colors) : buffer_format(o, c.colors);
  out.rotation = c.rotation;
  return out;
}

// Media bytes only ever move with the codec's lock held, except in the decoder; so do these.
bool take_format_change(Codec& c) {
  if (c.pending.empty() || !c.pending.front().format_change) return false;
  c.output_format = c.pending.front().format;
  c.pending.pop_front();
  return true;
}

int32_t free_slot(const std::vector<Codec::Slot>& slots) {
  for (size_t i = 0; i < slots.size(); ++i) {
    if (!slots[i].owned && !slots[i].showing) return int32_t(i);
  }
  return -1;
}

int32_t take_input(Codec& c) {
  if (c.input || c.pending.size() >= kMaxPending) return -1;
  const int32_t i = free_slot(c.inputs);
  if (i >= 0) c.inputs[size_t(i)].owned = true;
  return i;
}

int32_t take_output(Codec& c, BufferInfo* info) {
  if (c.pending.empty() || c.pending.front().format_change) return -1;
  const int32_t i = free_slot(c.outputs);
  if (i < 0) return -1;
  Codec::Slot& s = c.outputs[size_t(i)];
  s.owned = true;
  s.decoded = std::move(c.pending.front());
  s.format = c.output_format;
  s.decoded.data.reserve(1);  // an empty buffer (the end of the stream) has an address too
  c.pending.pop_front();
  // With a window, the buffer is CCodecBuffers' DummyContainerBuffer, of one byte.
  const size_t size = c.output ? std::min<size_t>(s.decoded.data.size(), 1) : s.decoded.data.size();
  *info = {0, int32_t(size), s.decoded.pts_us, s.decoded.flags | (s.decoded.eos ? media::kFlagEndOfStream : 0)};
  return i;
}

void post_error(Codec& c) {
  Codec* codec = &c;
  if (auto fn = c.callback.error) {
    c.events.push_back([fn, codec, data = c.userdata] { fn(codec, data, kErrorUnknown, 0, "decoding error"); });
  }
}

// Asynchronous mode: what the codec has for the application, as callbacks.
void progress(Codec& c) {
  if (!c.async || c.state != Codec::State::kStarted || c.failed) return;
  Codec* codec = &c;
  void* data = c.userdata;
  for (;;) {
    if (take_format_change(c)) {
      if (auto fn = c.callback.format_changed) {
        // The application's to delete, as the real one gives it.
        c.events.push_back([fn, codec, data, format = reported(c, c.output_format)] { fn(codec, data, output_format(format)); });
      }
      continue;
    }
    BufferInfo info{};
    const int32_t i = take_output(c, &info);
    if (i < 0) break;
    if (auto fn = c.callback.output_available) {
      c.events.push_back([fn, codec, data, i, info]() mutable { fn(codec, data, i, &info); });
    }
  }
  for (int32_t i; (i = take_input(c)) >= 0;) {
    if (auto fn = c.callback.input_available) {
      c.events.push_back([fn, codec, data, i] { fn(codec, data, i); });
    }
  }
}

void* AA_SYSV run_looper(void* data) {
  auto* c = static_cast<Codec*>(data);
  std::unique_lock<std::mutex> guard(c->lock);
  c->looper_id = std::this_thread::get_id();
  for (;;) {
    c->changed.wait(guard, [c] { return c->quit || !c->events.empty(); });
    if (c->quit) return nullptr;
    auto event = std::move(c->events.front());
    c->events.pop_front();
    c->in_callback = true;
    guard.unlock();
    event();
    guard.lock();
    c->in_callback = false;
    c->changed.notify_all();
  }
}

// No callback after this one's return, other than the one it is called from.
void drop_events(Codec& c, std::unique_lock<std::mutex>& guard) {
  c.events.clear();
  if (c.looper_id != std::this_thread::get_id()) c.changed.wait(guard, [&c] { return !c.in_callback; });
}

void wait_idle(Codec& c, std::unique_lock<std::mutex>& guard) {
  c.changed.wait(guard, [&c] { return !c.decoding; });
}

void reset(Codec& c, std::unique_lock<std::mutex>& guard) {
  wait_idle(c, guard);
  c.state = Codec::State::kInitialized;  // first: the callback being waited for makes no new event
  ++c.run;
  c.output.reset();
  if (auto input = std::exchange(c.input, nullptr)) {
    if (c.input_persists) {
      input->stop();
    } else {
      input->close();
    }
  }
  drop_events(c, guard);
  c.inputs.clear();
  c.outputs.clear();
  c.pending.clear();
  c.encoder = nullptr;
  c.decoder.reset();
  c.failed = false;
  c.async = false;
  c.callback = {};
  c.changed.notify_all();
}

bool same_type(std::string_view a, std::string_view b) {
  auto lower = [](char ch) { return ch >= 'A' && ch <= 'Z' ? char(ch + 32) : ch; };
  return std::equal(a.begin(), a.end(), b.begin(), b.end(), [&](char x, char y) { return lower(x) == lower(y); });
}

enum class Which { kDecoders, kEncoders, kAll };
Codec* create(Which which, const std::function<bool(const media::CodecDescription&)>& match, const std::string& what) {
  std::string why = "aucun codec";
  const auto found = [](const media::CodecDescription& d) {
    auto* c = new Codec;
    c->description = &d;
    c->alive->codec = c;
    return c;
  };
  if (which != Which::kEncoders) {
    for (const media::CodecDescription& d : media::codec_descriptions()) {
      if (match(d) && media::decoder_available(d.mime, &why)) return found(d);
    }
  }
  if (which != Which::kDecoders) {
    for (const media::CodecDescription& d : media::encoder_descriptions()) {
      if (match(d) && media::encoder_available(d.mime, &why)) return found(d);
    }
  }
  log_error("NdkMediaCodec", "Failed to create codec " + what + " (" + why + ")");
  return nullptr;
}

Codec* AA_SYSV codec_by_name(const char* name) {
  if (!name) return nullptr;
  return create(Which::kAll, [&](const media::CodecDescription& d) { return media::named(d, name); }, name);
}
Codec* AA_SYSV codec_decoder(const char* mime) {
  if (!mime) return nullptr;
  return create(Which::kDecoders, [&](const media::CodecDescription& d) { return same_type(mime, d.mime); }, mime);
}
Codec* AA_SYSV codec_encoder(const char* mime) {
  if (!mime) return nullptr;
  return create(Which::kEncoders, [&](const media::CodecDescription& d) { return same_type(mime, d.mime); }, std::string("encoder for ") + mime);
}

int32_t AA_SYSV codec_delete(Codec* c) {
  if (!c) return kOk;
  {
    std::lock_guard<std::mutex> last(c->alive->lock);
    c->alive->codec = nullptr;
  }
  {
    std::unique_lock<std::mutex> guard(c->lock);
    reset(*c, guard);
    c->quit = true;
    c->changed.notify_all();
    c->changed.wait(guard, [c] { return !c->in_input_surface; });
  }
  if (c->looper) shim<int AA_SYSV(int64_t, void**)>("pthread_join")(c->looper, nullptr);
  delete c;
  return kOk;
}

int32_t configure_encoder(Codec& c, const MediaFormat& format) {
  media::EncoderRequest request;
  for (const auto& [key, value] : format.entries) {
    if (const auto* i = std::get_if<int32_t>(&value)) request.numbers[key] = *i;
    if (const auto* l = std::get_if<int64_t>(&value)) request.numbers[key] = double(*l);
    if (const auto* f = std::get_if<float>(&value); f && !std::isnan(*f)) request.numbers[key] = double(*f);
  }
  std::string why;
  auto encoding = media::encoder_config(c.description->mime, request, &why);
  auto encoder = encoding ? media::Encoder::create(*encoding, &why) : nullptr;
  if (!encoder) {
    log_error("NdkMediaCodec", "configure: " + why);
    return kErrorUnknown;
  }
  c.encoding = std::move(*encoding);
  c.request = std::move(request);
  c.colors = {c.encoding.color_standard, c.encoding.color_range, c.encoding.color_transfer};
  c.rotation = 0;
  c.max_input_size = media::encoder_input_size(c.encoding);
  c.encoder = encoder.get();
  c.decoder = std::move(encoder);
  c.output_format = c.decoder->initial_format();
  c.state = Codec::State::kConfigured;
  return kOk;
}

int32_t AA_SYSV codec_configure(Codec* c, const MediaFormat* format, void* window, void* crypto, uint32_t flags) {
  if (!c || !format) return kErrorInvalidParameter;
  std::unique_lock<std::mutex> guard(c->lock);
  const bool encoder = media::is_encoder(*c->description);
  if (c->state != Codec::State::kInitialized || encoder != ((flags & kConfigureEncode) != 0)) return kErrorUnknown;
  if (crypto) {
    log_error("NdkMediaCodec", "[AnyAndroid] AMediaCrypto non pris en charge");
    return kErrorUnsupported;
  }
  if (encoder) return configure_encoder(*c, *format);
  media::CodecConfig config;
  config.mime = c->description->mime;
  config.sample_rate = format->int32("sample-rate");
  config.channels = format->int32("channel-count");
  if (const int32_t* encoding = format->get<int32_t>("pcm-encoding")) config.pcm_encoding = *encoding;
  config.adts = format->int32("is-adts") != 0;
  if (const int32_t* delay = format->get<int32_t>("encoder-delay")) config.encoder_delay = *delay;
  if (const int32_t* padding = format->get<int32_t>("encoder-padding")) config.encoder_padding = *padding;
  config.width = format->int32("width");
  config.height = format->int32("height");
  config.color_format = format->int32("color-format");
  if (const auto* csd = format->get<std::vector<uint8_t>>("csd-0")) config.csd0 = *csd;
  if (const auto* csd = format->get<std::vector<uint8_t>>("csd-1")) config.csd1 = *csd;
  if (const auto* csd = format->get<std::vector<uint8_t>>("csd-2")) config.csd2 = *csd;
  const bool video = config.mime.rfind("video/", 0) == 0, shown = video && (window || (flags & kConfigureDetachedSurface));
  const int32_t color_format = config.color_format;
  VideoOutput::Options options;
  if (shown) {
    config.color_format = media::kColorYUV420SemiPlanar;  // the decoder's own, for the window
    options.rotation = format->int32("rotation-degrees");
    if (const int32_t* drop = format->get<int32_t>("allow-frame-drop")) options.may_drop = *drop != 0;
  }
  options.colors = {format->int32("color-standard"), format->int32("color-range"), format->int32("color-transfer")};
  std::string error;
  auto decoder = media::Decoder::create(config, &error);
  if (!decoder) {
    log_error("NdkMediaCodec", "configure: " + error);
    return kErrorUnknown;
  }
  std::shared_ptr<VideoOutput> output;
  if (shown) {
    const int64_t surface = native_window_surface(window);
    if (!window || surface) output = VideoOutput::open(native_graphics_runtime(), surface, options);
    if (!output) {
      log_error("NdkMediaCodec", "configure: the window has no surface");
      return kErrorUnknown;
    }
  }
  c->output = std::move(output);
  c->color_format = color_format;
  c->colors = options.colors;
  c->rotation = format->int32("rotation-degrees");
  c->max_input_size = media::input_buffer_size(config, format->int32("max-input-size"));
  c->config = std::move(config);
  c->decoder = std::move(decoder);
  c->output_format = c->decoder->initial_format();
  c->state = Codec::State::kConfigured;
  return kOk;
}

// Bytes through the decoder or the encoder, without the lock, and what comes of them.
void feed(Codec& c, std::unique_lock<std::mutex>& guard, std::span<const uint8_t> bytes, int64_t time_us, uint32_t flags) {
  std::string error;
  std::deque<media::DecodedBuffer> decoded;
  c.decoding = true;
  guard.unlock();
  const bool ok = c.decoder->queue(bytes, time_us, flags, decoded, &error);
  guard.lock();
  c.decoding = false;
  std::move(decoded.begin(), decoded.end(), std::back_inserter(c.pending));
  if (!ok) {
    log_error("NdkMediaCodec", "queueInputBuffer: " + error);
    c.failed = true;
    if (c.async) post_error(c);
  }
}

// On the input surface's thread: a picture for the encoder, once it has room, or the end of the stream.
void surface_picture(Alive& alive, uint64_t run, const std::vector<uint8_t>& picture, int64_t time_us, bool end) {
  std::unique_lock<std::mutex> living(alive.lock);
  Codec* c = alive.codec;
  if (!c) return;
  std::unique_lock<std::mutex> guard(c->lock);
  c->in_input_surface = true;  // codec_delete waits for the end of this
  living.unlock();
  const auto gone = [&] { return c->run != run || c->failed; };
  c->changed.wait(guard, [&] {
    return gone() || (!c->decoding && c->state == Codec::State::kStarted && c->pending.size() < kMaxSurfacePending);
  });
  if (!gone()) {
    feed(*c, guard, picture, time_us, end ? media::kFlagEndOfStream : 0);
    progress(*c);
  }
  c->in_input_surface = false;
  c->changed.notify_all();
}

int32_t AA_SYSV codec_start(Codec* c) {
  if (!c) return kErrorInvalidParameter;
  std::lock_guard<std::mutex> guard(c->lock);
  if (c->state == Codec::State::kConfigured) {
    c->inputs.assign(c->input ? 0 : kInputBuffers, Codec::Slot{});
    c->outputs.assign(kOutputBuffers, Codec::Slot{});
    for (Codec::Slot& s : c->inputs) s.data.resize(size_t(c->max_input_size));
    if (c->input) {
      c->input->start([alive = c->alive, run = c->run](std::vector<uint8_t> picture, int64_t time_us, bool end) {
        surface_picture(*alive, run, picture, time_us, end);
      });
    }
  } else if (c->state != Codec::State::kFlushed) {
    return kErrorUnknown;
  }
  c->state = Codec::State::kStarted;
  progress(*c);
  c->changed.notify_all();
  return kOk;
}

int32_t AA_SYSV codec_stop(Codec* c) {
  if (!c) return kErrorInvalidParameter;
  std::unique_lock<std::mutex> guard(c->lock);
  reset(*c, guard);
  return kOk;
}

// Every buffer back to the codec. An asynchronous one then waits for AMediaCodec_start.
int32_t AA_SYSV codec_flush(Codec* c) {
  if (!c) return kErrorInvalidParameter;
  std::unique_lock<std::mutex> guard(c->lock);
  wait_idle(*c, guard);
  if ((c->state != Codec::State::kStarted && c->state != Codec::State::kFlushed) || c->failed) return kErrorUnknown;
  if (c->async) {
    c->state = Codec::State::kFlushed;
    drop_events(*c, guard);
  }
  c->decoder->flush();
  media::drop_decoded(c->pending);
  for (Codec::Slot& s : c->inputs) s.owned = false;
  for (Codec::Slot& s : c->outputs) s.owned = false;
  c->changed.notify_all();
  return kOk;
}

// Waits until `ready`, at most `timeout_us` microseconds (0: not at all, negative: without limit).
template <typename Ready>
bool wait_for(Codec& c, std::unique_lock<std::mutex>& guard, int64_t timeout_us, Ready ready) {
  if (timeout_us < 0) {
    c.changed.wait(guard, ready);
    return true;
  }
  constexpr int64_t kLongest = int64_t(3600) * 1000 * 1000;  // an hour: no overflow in the clock's unit
  return c.changed.wait_for(guard, std::chrono::microseconds(std::min(timeout_us, kLongest)), ready);
}

bool can_dequeue(const Codec& c) { return c.state == Codec::State::kStarted && !c.async && !c.failed; }

int64_t AA_SYSV codec_dequeue_input(Codec* c, int64_t timeout_us) {
  if (!c) return kErrorInvalidParameter;
  std::unique_lock<std::mutex> guard(c->lock);
  int32_t index = -1;
  if (!wait_for(*c, guard, timeout_us, [&] { return !can_dequeue(*c) || c->input || (index = take_input(*c)) >= 0; })) return kTryAgainLater;
  return index >= 0 ? index : kErrorUnknown;
}

int64_t AA_SYSV codec_dequeue_output(Codec* c, BufferInfo* info, int64_t timeout_us) {
  if (!c || !info) return kErrorInvalidParameter;
  std::unique_lock<std::mutex> guard(c->lock);
  int32_t index = -1;
  bool format = false;
  if (!wait_for(*c, guard, timeout_us, [&] {
        return !can_dequeue(*c) || (format = take_format_change(*c)) || (index = take_output(*c, info)) >= 0;
      })) {
    return kTryAgainLater;
  }
  if (format || index >= 0) c->changed.notify_all();  // room for an input buffer
  return format ? kOutputFormatChanged : index >= 0 ? index : kErrorUnknown;
}

int32_t AA_SYSV codec_queue_input(Codec* c, size_t index, int64_t offset, size_t size, uint64_t time, uint32_t flags) {
  if (!c) return kErrorInvalidParameter;
  std::unique_lock<std::mutex> guard(c->lock);
  wait_idle(*c, guard);
  if (c->state != Codec::State::kStarted || c->failed) return kErrorUnknown;
  if (index >= c->inputs.size() || !c->inputs[index].owned) return kErrorUnknown;
  Codec::Slot& s = c->inputs[index];
  if (offset < 0 || size_t(offset) > s.data.size() || size > s.data.size() - size_t(offset)) return kErrorUnknown;
  feed(*c, guard, {s.data.data() + offset, size}, int64_t(time), flags);
  s.owned = false;
  progress(*c);
  c->changed.notify_all();
  return kOk;
}

uint8_t* AA_SYSV codec_get_input(Codec* c, size_t index, size_t* size) {
  if (!c) return nullptr;
  std::lock_guard<std::mutex> guard(c->lock);
  if (index >= c->inputs.size() || !c->inputs[index].owned) return nullptr;
  if (size) *size = c->inputs[index].data.size();
  return c->inputs[index].data.data();
}
uint8_t* AA_SYSV codec_get_output(Codec* c, size_t index, size_t* size) {
  if (!c) return nullptr;
  std::lock_guard<std::mutex> guard(c->lock);
  if (index >= c->outputs.size() || !c->outputs[index].owned) return nullptr;
  if (c->output) {
    static uint8_t dummy = 0;
    if (size) *size = 1;
    return &dummy;
  }
  if (size) *size = c->outputs[index].decoded.data.size();
  return c->outputs[index].decoded.data.data();
}

// On the output's thread: a picture left the codec's hands, shown or not (-1).
void picture_done(Alive& alive, uint64_t run, size_t index, int64_t pts_us, int64_t shown_at) {
  std::lock_guard<std::mutex> living(alive.lock);
  Codec* c = alive.codec;
  if (!c) return;
  std::lock_guard<std::mutex> guard(c->lock);
  if (c->run != run) return;
  c->outputs[index].showing = false;
  if (shown_at >= 0 && c->rendered && c->state == Codec::State::kStarted) {
    c->events.push_back([c, fn = c->rendered, data = c->rendered_userdata, pts_us, shown_at] { fn(c, data, pts_us, shown_at); });
  }
  progress(*c);
  c->changed.notify_all();
}

// Shown at `when` (System.nanoTime), at once at the picture's media time when it is null, or not.
int32_t release_output(Codec* c, size_t index, bool show, const int64_t* when) {
  if (!c) return kErrorInvalidParameter;
  std::lock_guard<std::mutex> guard(c->lock);
  if (c->failed || index >= c->outputs.size() || !c->outputs[index].owned) return kErrorUnknown;
  Codec::Slot& s = c->outputs[index];
  s.owned = false;
  if (c->output && show && !s.decoded.data.empty()) {
    s.showing = true;
    const int64_t pts_us = s.decoded.pts_us;
    c->output->show(std::move(s.decoded.data), s.format, when ? *when : pts_us * 1000,
                    [alive = c->alive, run = c->run, index, pts_us](int64_t shown_at) {
                      picture_done(*alive, run, index, pts_us, shown_at);
                    });
  }
  progress(*c);
  c->changed.notify_all();
  return kOk;
}
int32_t AA_SYSV codec_release_output(Codec* c, size_t index, bool show) { return release_output(c, index, show, nullptr); }
int32_t AA_SYSV codec_release_output_at(Codec* c, size_t index, int64_t when) { return release_output(c, index, true, &when); }

MediaFormat* AA_SYSV codec_output_format(Codec* c) {
  if (!c) return nullptr;
  std::lock_guard<std::mutex> guard(c->lock);
  if (c->state == Codec::State::kInitialized || c->failed) return new MediaFormat;
  return output_format(reported(*c, c->output_format));
}
MediaFormat* AA_SYSV codec_buffer_format(Codec* c, size_t index) {
  if (!c) return nullptr;
  std::lock_guard<std::mutex> guard(c->lock);
  return index < c->outputs.size() && c->outputs[index].owned ? output_format(reported(*c, c->outputs[index].format)) : new MediaFormat;
}
MediaFormat* AA_SYSV codec_input_format(Codec* c) {
  if (!c) return nullptr;
  std::lock_guard<std::mutex> guard(c->lock);
  if (c->encoder && !c->failed) {
    media::EncoderConfig raw = c->encoding;
    raw.color_standard = c->colors.standard, raw.color_range = c->colors.range, raw.color_transfer = c->colors.transfer;
    MediaFormat* of = from_container(media::raw_format(raw));
    if (raw.width > 0) of->set("crop", Rect{0, 0, raw.width - 1, raw.height - 1});
    return of;
  }
  auto* f = new MediaFormat;
  if (c->state == Codec::State::kInitialized || c->failed) return f;
  f->set("mime", c->config.mime);
  if (c->config.mime.rfind("audio/", 0) == 0) {
    f->set("sample-rate", c->config.sample_rate);
    f->set("channel-count", c->config.channels);
  } else {
    f->set("width", c->config.width);
    f->set("height", c->config.height);
  }
  f->set("max-input-size", c->max_input_size);
  return f;
}

int32_t AA_SYSV codec_get_name(Codec* c, char** out) {
  if (!c || !out) return kErrorInvalidParameter;
  const std::string_view name = c->description->name;
  *out = new char[name.size() + 1]();
  std::copy(name.begin(), name.end(), *out);
  return kOk;
}
void AA_SYSV codec_release_name(Codec*, char* name) { delete[] name; }

// The thread of the callbacks, on the first one asked for.
bool start_looper(Codec& c) {
  if (c.looper) return true;
  using Start = void* AA_SYSV(void*);
  if (shim<int AA_SYSV(int64_t*, const void*, Start*, void*)>("pthread_create")(&c.looper, nullptr, &run_looper, &c) != 0) {
    c.looper = 0;
    return false;
  }
  shim<int AA_SYSV(int64_t, const char*)>("pthread_setname_np")(c.looper, "NDK MediaCodec_");
  return true;
}

// Before the codec runs (MediaCodec::setCallback refuses an executing one); a structure of null
// pointers brings the synchronous mode back.
int32_t AA_SYSV codec_set_async(Codec* c, AsyncCallback callback, void* userdata) {
  if (!c) return kErrorInvalidParameter;
  std::unique_lock<std::mutex> guard(c->lock);
  if (c->state == Codec::State::kStarted || c->state == Codec::State::kFlushed) return kErrorUnknown;
  drop_events(*c, guard);
  c->async = callback.input_available || callback.output_available || callback.format_changed || callback.error;
  c->callback = callback;
  c->userdata = userdata;
  if (c->async && !start_looper(*c)) {
    c->async = false;
    return kErrorUnknown;
  }
  return kOk;
}

// Parameters change nothing in these decoders.
int32_t AA_SYSV codec_set_parameters(Codec* c, const MediaFormat* f) {
  if (!c || !f) return kErrorInvalidParameter;
  std::unique_lock<std::mutex> guard(c->lock);
  wait_idle(*c, guard);
  if (!c->encoder) return kOk;
  media::EncoderRequest request;
  for (const auto& [key, value] : f->entries) {
    if (const auto* i = std::get_if<int32_t>(&value)) request.numbers[key] = *i;
    if (const auto* l = std::get_if<int64_t>(&value)) request.numbers[key] = double(*l);
  }
  set_encoder_parameters(*c->encoder, c->input.get(), request);
  return kOk;
}
int32_t AA_SYSV codec_set_output_surface(Codec* c, void* window) {
  if (!c) return kErrorInvalidParameter;
  std::lock_guard<std::mutex> guard(c->lock);
  const int64_t surface = native_window_surface(window);
  return c->output && surface && c->output->set_surface(surface) ? kOk : kErrorUnknown;
}
// The window of a new input surface, a reference for the caller.
void* input_window(std::shared_ptr<VideoInput> input) {
  void* window = nullptr;
  try {
    rt::NativeAccess access(native_graphics_runtime());
    const int64_t surface = consumer_surface(std::move(input));
    window = native_window_of(surface);
    release_native_surface(surface);  // the window has its own
  } catch (...) {  // the runtime ends
  }
  return window;
}

// With the lock.
int32_t attach_input(Codec& c, std::shared_ptr<VideoInput> input, bool persists) {
  if (c.state != Codec::State::kConfigured || !c.encoder || c.encoding.width <= 0) return kErrorUnknown;
  if (auto before = std::exchange(c.input, nullptr); before && before != input) before->close();
  c.colors = with_default_colors(c.colors, c.encoding.width, c.encoding.height);
  c.input = std::move(input);
  c.input_persists = persists;
  c.encoder->take_nv12();
  c.input->configure(video_input_options(c.encoding, c.request));
  return kOk;
}

int32_t AA_SYSV codec_set_input_surface(Codec* c, void* window) {
  if (!c || !window) return kErrorInvalidParameter;
  auto input = std::dynamic_pointer_cast<VideoInput>(native_surface_consumer(native_window_surface(window)));
  if (!input) return kErrorInvalidParameter;
  std::lock_guard<std::mutex> guard(c->lock);
  return attach_input(*c, std::move(input), true);
}
int32_t AA_SYSV codec_create_persistent_surface(void** window) {
  if (!window) return kErrorInvalidParameter;
  *window = input_window(VideoInput::create());
  return *window ? kOk : kErrorUnknown;
}
int32_t AA_SYSV codec_set_rendered_callback(Codec* c, FrameRendered callback, void* userdata) {
  if (!c) return kErrorInvalidParameter;
  std::lock_guard<std::mutex> guard(c->lock);
  if (callback && !start_looper(*c)) return kErrorUnknown;
  c->rendered = callback;
  c->rendered_userdata = userdata;
  return kOk;
}
int32_t AA_SYSV codec_create_input_surface(Codec* c, void** window) {
  if (!c || !window) return kErrorInvalidParameter;
  *window = nullptr;
  auto input = VideoInput::create();
  {
    std::lock_guard<std::mutex> guard(c->lock);
    if (const int32_t status = attach_input(*c, input, false)) return status;
  }
  *window = input_window(std::move(input));
  return *window ? kOk : kErrorUnknown;
}
int32_t AA_SYSV codec_signal_end_of_input(Codec* c) {
  if (!c) return kErrorInvalidParameter;
  std::shared_ptr<VideoInput> input;
  {
    std::lock_guard<std::mutex> guard(c->lock);
    if (c->state != Codec::State::kStarted && c->state != Codec::State::kFlushed) return kErrorInvalidOperation;
    input = c->input;
  }
  if (!input) return kErrorInvalidOperation;
  input->expect_end();
  egl::core_finish_images(*input);
  return input->signal_end() ? kOk : kErrorInvalidOperation;
}
bool AA_SYSV action_never(int32_t) { return false; }  // every error reported here is fatal

// --- AMediaDataSource -----------------------------------------------------------------------------

struct DataSource {
  void* userdata = nullptr;
  int64_t(AA_SYSV* read_at)(void* userdata, int64_t offset, void* buffer, size_t size) = nullptr;
  int64_t(AA_SYSV* get_size)(void* userdata) = nullptr;
  void(AA_SYSV* close)(void* userdata) = nullptr;
  int64_t(AA_SYSV* available)(void* userdata, int64_t offset) = nullptr;
};

DataSource* AA_SYSV ds_new() { return new DataSource; }
DataSource* AA_SYSV ds_new_uri(const char* uri, int, const char* const*) {
  log_error("NdkMediaDataSource", std::string("[AnyAndroid] source http non prise en charge : ") + (uri ? uri : "null"));
  return nullptr;
}
void AA_SYSV ds_delete(DataSource* s) { delete s; }
template <auto Member, typename T>
void AA_SYSV ds_set(DataSource* s, T value) {
  if (s) s->*Member = value;
}
void AA_SYSV ds_close(DataSource* s) {
  if (s && s->close) s->close(s->userdata);
}

// The application's source, which outlives the extractor.
class CallbackSource : public media::ByteSource {
 public:
  explicit CallbackSource(DataSource* source) : source_(source) {
    const int64_t n = source->get_size && source->userdata ? source->get_size(source->userdata) : -1;
    size_ = n > 0 ? uint64_t(n) : 0;
  }
  uint64_t size() override { return size_; }
  size_t read_at(uint64_t offset, std::span<uint8_t> out) override {
    size_t done = 0;
    while (source_->read_at && source_->userdata && done < out.size() && offset + done < size_) {
      const int64_t n = source_->read_at(source_->userdata, int64_t(offset + done), out.data() + done, out.size() - done);
      if (n <= 0) break;
      done += std::min(size_t(n), out.size() - done);
    }
    return done;
  }

 private:
  DataSource* source_;
  uint64_t size_ = 0;
};

// FileSource: its own descriptor, and the range of the file it covers.
class DescriptorSource : public media::ByteSource {
 public:
  DescriptorSource(int own_fd, int64_t offset, int64_t length) : fd_(own_fd) {
    alignas(8) uint8_t st[256] = {};  // struct stat of x86_64: st_size at 48
    int64_t size = 0;
    if (shim<int AA_SYSV(int, void*)>("fstat64")(fd_, st) == 0) std::memcpy(&size, st + 48, 8);
    offset_ = uint64_t(std::clamp<int64_t>(offset, 0, std::max<int64_t>(size, 0)));
    size_ = std::min(uint64_t(std::max<int64_t>(length, 0)), uint64_t(std::max<int64_t>(size, 0)) - offset_);
  }
  ~DescriptorSource() override { shim<int AA_SYSV(int)>("close")(fd_); }
  uint64_t size() override { return size_; }
  size_t read_at(uint64_t offset, std::span<uint8_t> out) override {
    static const auto pread = shim<int64_t AA_SYSV(int, void*, size_t, int64_t)>("pread64");
    if (offset >= size_) return 0;
    const size_t want = size_t(std::min<uint64_t>(out.size(), size_ - offset));
    size_t done = 0;
    while (done < want) {
      const int64_t n = pread(fd_, out.data() + done, want - done, int64_t(offset_ + offset + done));
      if (n <= 0) break;
      done += size_t(n);
    }
    return done;
  }

 private:
  int fd_;
  uint64_t offset_ = 0, size_ = 0;
};

// --- AMediaExtractor ------------------------------------------------------------------------------

struct NativeExtractor {
  std::mutex lock;
  std::unique_ptr<media::Extractor> extractor;  // none before a source
  // The next sample's bytes, read once for getSampleSize and readSampleData.
  const media::Sample* cached = nullptr;
  std::vector<uint8_t> bytes;

  // The next sample of the selected tracks; null at the end of the stream or without a source.
  const media::Sample* current(size_t* track) {
    const media::Sample* sample = nullptr;
    if (!extractor || extractor->current(track, &sample) != media::Extractor::Status::kOk) return nullptr;
    return sample;
  }
  bool load() {
    size_t track = 0;
    const media::Sample* sample = current(&track);
    if (!sample) return false;
    if (sample == cached) return true;
    cached = nullptr;
    if (!media::read_sample(extractor->source(), extractor->container().tracks[track], *sample, bytes)) return false;
    cached = sample;
    return true;
  }
};

int32_t open_source(NativeExtractor* e, std::shared_ptr<media::ByteSource> source) {
  std::lock_guard<std::mutex> guard(e->lock);
  if (e->extractor) return kErrorUnknown;
  media::Container container;
  std::string why;
  if (!media::open_container(*source, container, &why)) {
    log_error("NuMediaExtractor", "initMediaExtractor: failed to create MediaExtractor (" + why + ")");
    return kErrorUnknown;
  }
  e->extractor = std::make_unique<media::Extractor>(std::move(source), std::move(container));
  return kOk;
}

NativeExtractor* AA_SYSV ex_new() { return new NativeExtractor; }
int32_t AA_SYSV ex_delete(NativeExtractor* e) {
  delete e;
  return kOk;
}
int32_t AA_SYSV ex_set_fd(NativeExtractor* e, int fd, int64_t offset, int64_t length) {
  if (!e) return kErrorInvalidParameter;
  const int own = shim<int AA_SYSV(int)>("dup")(fd);
  if (own < 0) return kErrorUnknown;
  return open_source(e, std::make_shared<DescriptorSource>(own, offset, length));
}
int32_t AA_SYSV ex_set_path(NativeExtractor* e, const char* location) {
  if (!e || !location) return kErrorInvalidParameter;
  std::string_view path = location;
  if (path.starts_with("file://")) path.remove_prefix(7);
  if (path.find("://") != std::string_view::npos) {
    log_error("NdkMediaExtractor", "[AnyAndroid] source http non prise en charge : " + std::string(path));
    return kErrorUnsupported;
  }
  const int fd = shim<int AA_SYSV(const char*, int, int)>("open")(std::string(path).c_str(), 0, 0);
  if (fd < 0) return kErrorUnknown;
  return open_source(e, std::make_shared<DescriptorSource>(fd, 0, INT64_MAX));
}
int32_t AA_SYSV ex_set_custom(NativeExtractor* e, DataSource* source) {
  if (!e || !source) return kErrorInvalidParameter;
  return open_source(e, std::make_shared<CallbackSource>(source));
}

size_t AA_SYSV ex_track_count(NativeExtractor* e) {
  std::lock_guard<std::mutex> guard(e->lock);
  return e->extractor ? e->extractor->track_count() : 0;
}
MediaFormat* AA_SYSV ex_track_format(NativeExtractor* e, size_t index) {
  std::lock_guard<std::mutex> guard(e->lock);
  if (!e->extractor || index >= e->extractor->track_count()) return new MediaFormat;
  const media::Track& t = e->extractor->container().tracks[index];
  return t.format_valid ? from_container(t.format) : new MediaFormat;
}
MediaFormat* AA_SYSV ex_file_format(NativeExtractor* e) {
  std::lock_guard<std::mutex> guard(e->lock);
  return e->extractor ? from_container(e->extractor->container().format) : new MediaFormat;
}
int32_t AA_SYSV ex_select(NativeExtractor* e, size_t index) {
  std::lock_guard<std::mutex> guard(e->lock);
  return e->extractor && e->extractor->select_track(index) ? kOk : kErrorUnknown;
}
int32_t AA_SYSV ex_unselect(NativeExtractor* e, size_t index) {
  std::lock_guard<std::mutex> guard(e->lock);
  return e->extractor && e->extractor->unselect_track(index) ? kOk : kErrorUnknown;
}
int32_t AA_SYSV ex_seek(NativeExtractor* e, int64_t time_us, int32_t mode) {
  std::lock_guard<std::mutex> guard(e->lock);
  if (!e->extractor) return kErrorUnknown;
  const auto m = mode == 0 ? media::SeekMode::kPreviousSync : mode == 2 ? media::SeekMode::kClosestSync : media::SeekMode::kNextSync;
  e->extractor->seek_to(time_us, m);
  e->cached = nullptr;
  return kOk;
}
bool AA_SYSV ex_advance(NativeExtractor* e) {
  std::lock_guard<std::mutex> guard(e->lock);
  e->cached = nullptr;
  return e->extractor && e->extractor->advance() == media::Extractor::Status::kOk;
}
int64_t AA_SYSV ex_read(NativeExtractor* e, uint8_t* buffer, size_t capacity) {
  std::lock_guard<std::mutex> guard(e->lock);
  if (!e->load() || e->bytes.size() > capacity) return -1;
  std::copy(e->bytes.begin(), e->bytes.end(), buffer);
  return int64_t(e->bytes.size());
}
int64_t AA_SYSV ex_sample_size(NativeExtractor* e) {
  std::lock_guard<std::mutex> guard(e->lock);
  return e->load() ? int64_t(e->bytes.size()) : -1;
}
uint32_t AA_SYSV ex_sample_flags(NativeExtractor* e) {
  std::lock_guard<std::mutex> guard(e->lock);
  size_t track = 0;
  const media::Sample* s = e->current(&track);
  return !s ? uint32_t(-1) : s->sync ? kSampleSync : 0;
}
int32_t AA_SYSV ex_sample_track(NativeExtractor* e) {
  std::lock_guard<std::mutex> guard(e->lock);
  size_t track = 0;
  return e->current(&track) ? int32_t(track) : -1;
}
int64_t AA_SYSV ex_sample_time(NativeExtractor* e) {
  std::lock_guard<std::mutex> guard(e->lock);
  size_t track = 0;
  const media::Sample* s = e->current(&track);
  return s ? s->time_us : -1;
}
// The keys this extractor knows of a sample (not the real one's last-sample-index-in-chunk).
int32_t AA_SYSV ex_sample_format(NativeExtractor* e, MediaFormat* f) {
  if (!f) return kErrorInvalidParameter;
  std::lock_guard<std::mutex> guard(e->lock);
  size_t track = 0;
  const media::Sample* s = e->current(&track);
  if (!s) return kErrorUnknown;
  f->entries.clear();
  f->set("track-index", int32_t(track));
  f->set("mime", e->extractor->container().tracks[track].mime);
  if (!s->bytes) f->set("sample-file-offset", int64_t(s->offset));
  return kOk;
}
int64_t AA_SYSV ex_cached_duration(NativeExtractor*) { return -1; }  // not a network source
void* AA_SYSV ex_none(NativeExtractor*) { return nullptr; }          // nothing encrypted

// --- AMediaMuxer ----------------------------------------------------------------------------------

class DescriptorSink : public media::MuxerSink {
 public:
  explicit DescriptorSink(int own_fd) : fd_(own_fd) {}
  ~DescriptorSink() override { shim<int AA_SYSV(int)>("close")(fd_); }
  bool write_at(uint64_t offset, std::span<const uint8_t> data) override {
    static const auto pwrite = shim<int64_t AA_SYSV(int, const void*, size_t, int64_t)>("pwrite64");
    while (!data.empty()) {
      const int64_t n = pwrite(fd_, data.data(), data.size(), int64_t(offset));
      if (n <= 0) return false;
      offset += uint64_t(n);
      data = data.subspan(size_t(n));
    }
    return true;
  }

 private:
  int fd_;
};

struct NativeMuxer {
  std::mutex lock;
  std::unique_ptr<media::Muxer> muxer;
};

// The values the writer knows: whole numbers, texts and bytes.
media::Format to_container(const MediaFormat& f) {
  media::Format out;
  for (const auto& [key, value] : f.entries) {
    if (const auto* i = std::get_if<int32_t>(&value)) out.set_int32(key, *i);
    if (const auto* l = std::get_if<int64_t>(&value)) out.set_int64(key, *l);
    if (const auto* s = std::get_if<std::string>(&value)) out.set_string(key, *s);
    if (const auto* b = std::get_if<std::vector<uint8_t>>(&value)) out.set_buffer(key, *b);
  }
  return out;
}

NativeMuxer* AA_SYSV mux_new(int fd, int32_t format) {
  const int own = shim<int AA_SYSV(int)>("dup")(fd);
  if (own < 0) return nullptr;
  auto writer = media::Muxer::create(format, std::make_unique<DescriptorSink>(own),
                                     system_property("ro.build.version.release").value_or(std::string()));
  if (!writer) return nullptr;
  auto* m = new NativeMuxer;
  m->muxer = std::move(writer);
  return m;
}
void* AA_SYSV mux_append(int, int32_t) {
  log_error("NdkMediaMuxer", "[AnyAndroid] AMediaMuxer_append non pris en charge");
  return nullptr;
}
int32_t AA_SYSV mux_delete(NativeMuxer* m) {
  delete m;
  return kOk;
}
// translate_error: whatever the writer refuses is AMEDIA_ERROR_UNKNOWN.
template <typename Do>
int32_t with_muxer(NativeMuxer* m, Do&& what) {
  std::lock_guard<std::mutex> guard(m->lock);
  return what(*m->muxer) ? kOk : kErrorUnknown;
}
int32_t AA_SYSV mux_location(NativeMuxer* m, float latitude, float longitude) {
  return with_muxer(m, [&](media::Muxer& w) { return w.set_location(int32_t(latitude * 10000), int32_t(longitude * 10000)); });
}
int32_t AA_SYSV mux_orientation(NativeMuxer* m, int32_t degrees) {
  return with_muxer(m, [&](media::Muxer& w) { return w.set_orientation(degrees); });
}
int64_t AA_SYSV mux_add_track(NativeMuxer* m, const MediaFormat* f) {
  std::lock_guard<std::mutex> guard(m->lock);
  const int64_t track = f ? m->muxer->add_track(to_container(*f)) : -1;
  return track >= 0 ? track : kErrorUnknown;
}
int32_t AA_SYSV mux_start(NativeMuxer* m) {
  return with_muxer(m, [](media::Muxer& w) { return w.start(); });
}
int32_t AA_SYSV mux_stop(NativeMuxer* m) {
  return with_muxer(m, [](media::Muxer& w) { return w.stop(); });
}
int32_t AA_SYSV mux_write(NativeMuxer* m, size_t track, const uint8_t* data, const BufferInfo* info) {
  const std::span<const uint8_t> bytes(data + info->offset, size_t(std::max(0, info->size)));
  return with_muxer(m, [&](media::Muxer& w) { return w.write_sample(track, bytes, info->presentation_time_us, info->flags); });
}
int64_t AA_SYSV mux_track_count(NativeMuxer* m) {
  std::lock_guard<std::mutex> guard(m->lock);
  return m->muxer->track_count();
}
MediaFormat* AA_SYSV mux_track_format(NativeMuxer* m, size_t track) {
  std::lock_guard<std::mutex> guard(m->lock);
  const media::Format* f = m->muxer->track_format(track);
  return f ? from_container(*f) : nullptr;
}

// --- Symbols --------------------------------------------------------------------------------------

// The keys: variables that hold a string.
struct Key {
  const char* symbol;
  const char* value;
};
Key g_keys[] = {
#define AA_KEY(name, value) {"AMEDIAFORMAT_KEY_" name, value}
    AA_KEY("AAC_DRC_ATTENUATION_FACTOR", "aac-drc-cut-level"),
    AA_KEY("AAC_DRC_BOOST_FACTOR", "aac-drc-boost-level"),
    AA_KEY("AAC_DRC_HEAVY_COMPRESSION", "aac-drc-heavy-compression"),
    AA_KEY("AAC_DRC_TARGET_REFERENCE_LEVEL", "aac-target-ref-level"),
    AA_KEY("AAC_ENCODED_TARGET_LEVEL", "aac-encoded-target-level"),
    AA_KEY("AAC_MAX_OUTPUT_CHANNEL_COUNT", "aac-max-output-channel_count"),
    AA_KEY("AAC_PROFILE", "aac-profile"),
    AA_KEY("AAC_SBR_MODE", "aac-sbr-mode"),
    AA_KEY("ALBUM", "album"),
    AA_KEY("ALBUMART", "albumart"),
    AA_KEY("ALBUMARTIST", "albumartist"),
    AA_KEY("ALLOW_FRAME_DROP", "allow-frame-drop"),
    AA_KEY("ARTIST", "artist"),
    AA_KEY("AUDIO_PRESENTATION_INFO", "audio-presentation-info"),
    AA_KEY("AUDIO_PRESENTATION_PRESENTATION_ID", "audio-presentation-presentation-id"),
    AA_KEY("AUDIO_PRESENTATION_PROGRAM_ID", "audio-presentation-program-id"),
    AA_KEY("AUDIO_SESSION_ID", "audio-session-id"),
    AA_KEY("AUTHOR", "author"),
    AA_KEY("BITRATE_MODE", "bitrate-mode"),
    AA_KEY("BIT_RATE", "bitrate"),
    AA_KEY("BITS_PER_SAMPLE", "bits-per-sample"),
    AA_KEY("BUFFER_BATCH_MAX_OUTPUT_SIZE", "buffer-batch-max-output-size"),
    AA_KEY("BUFFER_BATCH_THRESHOLD_OUTPUT_SIZE", "buffer-batch-threshold-output-size"),
    AA_KEY("CAPTURE_RATE", "capture-rate"),
    AA_KEY("CDTRACKNUMBER", "cdtracknum"),
    AA_KEY("CHANNEL_COUNT", "channel-count"),
    AA_KEY("CHANNEL_MASK", "channel-mask"),
    AA_KEY("COLOR_FORMAT", "color-format"),
    AA_KEY("COLOR_RANGE", "color-range"),
    AA_KEY("COLOR_STANDARD", "color-standard"),
    AA_KEY("COLOR_TRANSFER", "color-transfer"),
    AA_KEY("COMPILATION", "compilation"),
    AA_KEY("COMPLEXITY", "complexity"),
    AA_KEY("COMPOSER", "composer"),
    AA_KEY("CREATE_INPUT_SURFACE_SUSPENDED", "create-input-buffers-suspended"),
    AA_KEY("CRYPTO_DEFAULT_IV_SIZE", "crypto-default-iv-size"),
    AA_KEY("CRYPTO_ENCRYPTED_BYTE_BLOCK", "crypto-encrypted-byte-block"),
    AA_KEY("CRYPTO_ENCRYPTED_SIZES", "crypto-encrypted-sizes"),
    AA_KEY("CRYPTO_IV", "crypto-iv"),
    AA_KEY("CRYPTO_KEY", "crypto-key"),
    AA_KEY("CRYPTO_MODE", "crypto-mode"),
    AA_KEY("CRYPTO_PLAIN_SIZES", "crypto-plain-sizes"),
    AA_KEY("CRYPTO_SKIP_BYTE_BLOCK", "crypto-skip-byte-block"),
    AA_KEY("CSD", "csd"),
    AA_KEY("CSD_0", "csd-0"),
    AA_KEY("CSD_1", "csd-1"),
    AA_KEY("CSD_2", "csd-2"),
    AA_KEY("CSD_AVC", "csd-avc"),
    AA_KEY("CSD_HEVC", "csd-hevc"),
    AA_KEY("CSD_VVC", "csd-vvc"),
    AA_KEY("D263", "d263"),
    AA_KEY("DATE", "date"),
    AA_KEY("DISCNUMBER", "discnum"),
    AA_KEY("DISPLAY_CROP", "crop"),
    AA_KEY("DISPLAY_HEIGHT", "display-height"),
    AA_KEY("DISPLAY_WIDTH", "display-width"),
    AA_KEY("DURATION", "durationUs"),
    AA_KEY("ENCODER_DELAY", "encoder-delay"),
    AA_KEY("ENCODER_PADDING", "encoder-padding"),
    AA_KEY("ESDS", "esds"),
    AA_KEY("EXIF_OFFSET", "exif-offset"),
    AA_KEY("EXIF_SIZE", "exif-size"),
    AA_KEY("FLAC_COMPRESSION_LEVEL", "flac-compression-level"),
    AA_KEY("FRAME_COUNT", "frame-count"),
    AA_KEY("FRAME_RATE", "frame-rate"),
    AA_KEY("GENRE", "genre"),
    AA_KEY("GRID_COLUMNS", "grid-cols"),
    AA_KEY("GRID_ROWS", "grid-rows"),
    AA_KEY("HAPTIC_CHANNEL_COUNT", "haptic-channel-count"),
    AA_KEY("HDR10_PLUS_INFO", "hdr10-plus-info"),
    AA_KEY("HDR_ST2094_50_INFO", "hdr-st2094-50-info"),
    AA_KEY("HDR_STATIC_INFO", "hdr-static-info"),
    AA_KEY("HEIGHT", "height"),
    AA_KEY("HORIZONTAL_FLIP", "horizontal-flip"),
    AA_KEY("ICC_PROFILE", "icc-profile"),
    AA_KEY("IMPORTANCE", "importance"),
    AA_KEY("INTRA_REFRESH_PERIOD", "intra-refresh-period"),
    AA_KEY("IS_ADTS", "is-adts"),
    AA_KEY("IS_AUTOSELECT", "is-autoselect"),
    AA_KEY("IS_DEFAULT", "is-default"),
    AA_KEY("IS_FORCED_SUBTITLE", "is-forced-subtitle"),
    AA_KEY("IS_SYNC_FRAME", "is-sync-frame"),
    AA_KEY("I_FRAME_INTERVAL", "i-frame-interval"),
    AA_KEY("LANGUAGE", "language"),
    AA_KEY("LAST_SAMPLE_INDEX_IN_CHUNK", "last-sample-index-in-chunk"),
    AA_KEY("LATENCY", "latency"),
    AA_KEY("LEVEL", "level"),
    AA_KEY("LOCATION", "location"),
    AA_KEY("LOOP", "loop"),
    AA_KEY("LOW_LATENCY", "low-latency"),
    AA_KEY("LYRICIST", "lyricist"),
    AA_KEY("MANUFACTURER", "manufacturer"),
    AA_KEY("MAX_BIT_RATE", "max-bitrate"),
    AA_KEY("MAX_B_FRAMES", "max-bframes"),
    AA_KEY("MAX_FPS_TO_ENCODER", "max-fps-to-encoder"),
    AA_KEY("MAX_HEIGHT", "max-height"),
    AA_KEY("MAX_INPUT_SIZE", "max-input-size"),
    AA_KEY("MAX_PTS_GAP_TO_ENCODER", "max-pts-gap-to-encoder"),
    AA_KEY("MAX_WIDTH", "max-width"),
    AA_KEY("MIME", "mime"),
    AA_KEY("MPEG2_STREAM_HEADER", "mpeg2-stream-header"),
    AA_KEY("MPEGH_COMPATIBLE_SETS", "mpegh-compatible-sets"),
    AA_KEY("MPEGH_PROFILE_LEVEL_INDICATION", "mpegh-profile-level-indication"),
    AA_KEY("MPEGH_REFERENCE_CHANNEL_LAYOUT", "mpegh-reference-channel-layout"),
    AA_KEY("MPEG_USER_DATA", "mpeg-user-data"),
    AA_KEY("OPERATING_RATE", "operating-rate"),
    AA_KEY("PCM_BIG_ENDIAN", "pcm-big-endian"),
    AA_KEY("PCM_ENCODING", "pcm-encoding"),
    AA_KEY("PICTURE_TYPE", "picture-type"),
    AA_KEY("PRIORITY", "priority"),
    AA_KEY("PROFILE", "profile"),
    AA_KEY("PSSH", "pssh"),
    AA_KEY("PUSH_BLANK_BUFFERS_ON_STOP", "push-blank-buffers-on-shutdown"),
    AA_KEY("REPEAT_PREVIOUS_FRAME_AFTER", "repeat-previous-frame-after"),
    AA_KEY("ROTATION", "rotation-degrees"),
    AA_KEY("SAMPLE_FILE_OFFSET", "sample-file-offset"),
    AA_KEY("SAMPLE_RATE", "sample-rate"),
    AA_KEY("SAMPLE_TIME_BEFORE_APPEND", "sample-time-before-append"),
    AA_KEY("SAR_HEIGHT", "sar-height"),
    AA_KEY("SAR_WIDTH", "sar-width"),
    AA_KEY("SEI", "sei"),
    AA_KEY("SLICE_HEIGHT", "slice-height"),
    AA_KEY("SLOW_MOTION_MARKERS", "slow-motion-markers"),
    AA_KEY("STRIDE", "stride"),
    AA_KEY("TARGET_TIME", "target-time"),
    AA_KEY("TEMPORAL_LAYERING", "ts-schema"),
    AA_KEY("TEMPORAL_LAYER_COUNT", "temporal-layer-count"),
    AA_KEY("TEMPORAL_LAYER_ID", "temporal-layer-id"),
    AA_KEY("TEXT_FORMAT_DATA", "text-format-data"),
    AA_KEY("THUMBNAIL_CSD_AV1C", "thumbnail-csd-av1c"),
    AA_KEY("THUMBNAIL_CSD_HEVC", "thumbnail-csd-hevc"),
    AA_KEY("THUMBNAIL_HEIGHT", "thumbnail-height"),
    AA_KEY("THUMBNAIL_TIME", "thumbnail-time"),
    AA_KEY("THUMBNAIL_WIDTH", "thumbnail-width"),
    AA_KEY("TILE_HEIGHT", "tile-height"),
    AA_KEY("TILE_WIDTH", "tile-width"),
    AA_KEY("TIME_US", "timeUs"),
    AA_KEY("TITLE", "title"),
    AA_KEY("TRACK_ID", "track-id"),
    AA_KEY("TRACK_INDEX", "track-index"),
    AA_KEY("VALID_SAMPLES", "valid-samples"),
    AA_KEY("VIDEO_BITRATE_LAYERING", "video-bitrate-layering"),
    AA_KEY("VIDEO_ENCODING_STATISTICS_LEVEL", "video-encoding-statistics-level"),
    AA_KEY("VIDEO_QP_AVERAGE", "video-qp-average"),
    AA_KEY("WIDTH", "width"),
    AA_KEY("XMP_OFFSET", "xmp-offset"),
    AA_KEY("XMP_SIZE", "xmp-size"),
    AA_KEY("YEAR", "year"),
#undef AA_KEY
    {"AMEDIAFORMAT_VIDEO_QP_B_MAX", "video-qp-b-max"},
    {"AMEDIAFORMAT_VIDEO_QP_B_MIN", "video-qp-b-min"},
    {"AMEDIAFORMAT_VIDEO_QP_I_MAX", "video-qp-i-max"},
    {"AMEDIAFORMAT_VIDEO_QP_I_MIN", "video-qp-i-min"},
    {"AMEDIAFORMAT_VIDEO_QP_MAX", "video-qp-max"},
    {"AMEDIAFORMAT_VIDEO_QP_MIN", "video-qp-min"},
    {"AMEDIAFORMAT_VIDEO_QP_P_MAX", "video-qp-p-max"},
    {"AMEDIAFORMAT_VIDEO_QP_P_MIN", "video-qp-p-min"},
    {"AMEDIACODEC_KEY_HDR10_PLUS_INFO", "hdr10-plus-info"},
    {"AMEDIACODEC_KEY_LOW_LATENCY", "low-latency"},
    {"AMEDIACODEC_KEY_OFFSET_TIME", "time-offset-us"},
    {"AMEDIACODEC_KEY_REQUEST_SYNC_FRAME", "request-sync"},
    {"AMEDIACODEC_KEY_SUSPEND", "drop-input-frames"},
    {"AMEDIACODEC_KEY_SUSPEND_TIME", "drop-start-time-us"},
    {"AMEDIACODEC_KEY_VIDEO_BITRATE", "video-bitrate"},
};

const std::unordered_map<std::string_view, void*>& symbols() {
  static const auto* table = [] {
    auto* t = new std::unordered_map<std::string_view, void*>{
        {"AMediaFormat_new", addr(&fmt_new)},
        {"AMediaFormat_delete", addr(&fmt_delete)},
        {"AMediaFormat_clear", addr(&fmt_clear)},
        {"AMediaFormat_copy", addr(&fmt_copy)},
        {"AMediaFormat_toString", addr(&fmt_to_string)},
        {"AMediaFormat_getInt32", addr(&fmt_get<int32_t>)},
        {"AMediaFormat_getInt64", addr(&fmt_get<int64_t>)},
        {"AMediaFormat_getSize", addr(&fmt_get<size_t>)},
        {"AMediaFormat_getFloat", addr(&fmt_get<float>)},
        {"AMediaFormat_getDouble", addr(&fmt_get<double>)},
        {"AMediaFormat_getRect", addr(&fmt_get_rect)},
        {"AMediaFormat_getBuffer", addr(&fmt_get_buffer)},
        {"AMediaFormat_getString", addr(&fmt_get_string)},
        {"AMediaFormat_setInt32", addr(&fmt_set<int32_t>)},
        {"AMediaFormat_setInt64", addr(&fmt_set<int64_t>)},
        {"AMediaFormat_setSize", addr(&fmt_set<size_t>)},
        {"AMediaFormat_setFloat", addr(&fmt_set<float>)},
        {"AMediaFormat_setDouble", addr(&fmt_set<double>)},
        {"AMediaFormat_setRect", addr(&fmt_set_rect)},
        {"AMediaFormat_setBuffer", addr(&fmt_set_buffer)},
        {"AMediaFormat_setString", addr(&fmt_set_string)},

        {"AMediaCodec_createCodecByName", addr(&codec_by_name)},
        {"AMediaCodec_createDecoderByType", addr(&codec_decoder)},
        {"AMediaCodec_createEncoderByType", addr(&codec_encoder)},
        {"AMediaCodec_delete", addr(&codec_delete)},
        {"AMediaCodec_configure", addr(&codec_configure)},
        {"AMediaCodec_start", addr(&codec_start)},
        {"AMediaCodec_stop", addr(&codec_stop)},
        {"AMediaCodec_flush", addr(&codec_flush)},
        {"AMediaCodec_dequeueInputBuffer", addr(&codec_dequeue_input)},
        {"AMediaCodec_dequeueOutputBuffer", addr(&codec_dequeue_output)},
        {"AMediaCodec_queueInputBuffer", addr(&codec_queue_input)},
        {"AMediaCodec_getInputBuffer", addr(&codec_get_input)},
        {"AMediaCodec_getOutputBuffer", addr(&codec_get_output)},
        {"AMediaCodec_releaseOutputBuffer", addr(&codec_release_output)},
        {"AMediaCodec_releaseOutputBufferAtTime", addr(&codec_release_output_at)},
        {"AMediaCodec_getOutputFormat", addr(&codec_output_format)},
        {"AMediaCodec_getInputFormat", addr(&codec_input_format)},
        {"AMediaCodec_getBufferFormat", addr(&codec_buffer_format)},
        {"AMediaCodec_getName", addr(&codec_get_name)},
        {"AMediaCodec_releaseName", addr(&codec_release_name)},
        {"AMediaCodec_setAsyncNotifyCallback", addr(&codec_set_async)},
        {"AMediaCodec_setParameters", addr(&codec_set_parameters)},
        {"AMediaCodec_setOutputSurface", addr(&codec_set_output_surface)},
        {"AMediaCodec_setInputSurface", addr(&codec_set_input_surface)},
        {"AMediaCodec_setOnFrameRenderedCallback", addr(&codec_set_rendered_callback)},
        {"AMediaCodec_createPersistentInputSurface", addr(&codec_create_persistent_surface)},
        {"AMediaCodec_createInputSurface", addr(&codec_create_input_surface)},
        {"AMediaCodec_signalEndOfInputStream", addr(&codec_signal_end_of_input)},
        {"AMediaCodecActionCode_isRecoverable", addr(&action_never)},
        {"AMediaCodecActionCode_isTransient", addr(&action_never)},

        {"AMediaDataSource_new", addr(&ds_new)},
        {"AMediaDataSource_newUri", addr(&ds_new_uri)},
        {"AMediaDataSource_delete", addr(&ds_delete)},
        {"AMediaDataSource_setUserdata", addr(&ds_set<&DataSource::userdata, void*>)},
        {"AMediaDataSource_setReadAt", addr(&ds_set<&DataSource::read_at, decltype(DataSource::read_at)>)},
        {"AMediaDataSource_setGetSize", addr(&ds_set<&DataSource::get_size, decltype(DataSource::get_size)>)},
        {"AMediaDataSource_setClose", addr(&ds_set<&DataSource::close, decltype(DataSource::close)>)},
        {"AMediaDataSource_setGetAvailableSize", addr(&ds_set<&DataSource::available, decltype(DataSource::available)>)},
        {"AMediaDataSource_close", addr(&ds_close)},

        {"AMediaExtractor_new", addr(&ex_new)},
        {"AMediaExtractor_delete", addr(&ex_delete)},
        {"AMediaExtractor_setDataSourceFd", addr(&ex_set_fd)},
        {"AMediaExtractor_setDataSource", addr(&ex_set_path)},
        {"AMediaExtractor_setDataSourceCustom", addr(&ex_set_custom)},
        {"AMediaExtractor_getTrackCount", addr(&ex_track_count)},
        {"AMediaExtractor_getTrackFormat", addr(&ex_track_format)},
        {"AMediaExtractor_getFileFormat", addr(&ex_file_format)},
        {"AMediaExtractor_selectTrack", addr(&ex_select)},
        {"AMediaExtractor_unselectTrack", addr(&ex_unselect)},
        {"AMediaExtractor_seekTo", addr(&ex_seek)},
        {"AMediaExtractor_advance", addr(&ex_advance)},
        {"AMediaExtractor_readSampleData", addr(&ex_read)},
        {"AMediaExtractor_getSampleSize", addr(&ex_sample_size)},
        {"AMediaExtractor_getSampleFlags", addr(&ex_sample_flags)},
        {"AMediaExtractor_getSampleTrackIndex", addr(&ex_sample_track)},
        {"AMediaExtractor_getSampleTime", addr(&ex_sample_time)},
        {"AMediaExtractor_getSampleFormat", addr(&ex_sample_format)},
        {"AMediaExtractor_getCachedDuration", addr(&ex_cached_duration)},
        {"AMediaExtractor_getPsshInfo", addr(&ex_none)},
        {"AMediaExtractor_getSampleCryptoInfo", addr(&ex_none)},

        {"AMediaMuxer_new", addr(&mux_new)},
        {"AMediaMuxer_append", addr(&mux_append)},
        {"AMediaMuxer_delete", addr(&mux_delete)},
        {"AMediaMuxer_setLocation", addr(&mux_location)},
        {"AMediaMuxer_setOrientationHint", addr(&mux_orientation)},
        {"AMediaMuxer_addTrack", addr(&mux_add_track)},
        {"AMediaMuxer_start", addr(&mux_start)},
        {"AMediaMuxer_stop", addr(&mux_stop)},
        {"AMediaMuxer_writeSampleData", addr(&mux_write)},
        {"AMediaMuxer_getTrackCount", addr(&mux_track_count)},
        {"AMediaMuxer_getTrackFormat", addr(&mux_track_format)},
    };
    for (Key& k : g_keys) t->emplace(k.symbol, &k.value);
    return t;
  }();
  return *table;
}

}  // namespace

void* media_symbol(std::string_view name) {
  auto it = symbols().find(name);
  return it == symbols().end() ? nullptr : it->second;
}

}  // namespace aa::bridge
