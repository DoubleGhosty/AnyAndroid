#pragma once
// What the tests of the media files share (test_media_gapless.cpp, test_media_fragments.cpp,
// test_media_flac.cpp, test_media_mkv.cpp...): reading a file through an Extractor, its sound through a Decoder or through
// libmediandk, the boxes of an MP4, and a measure of the 440 Hz sine the samples hold.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "bionic/bionic.h"
#include "elf/elf_loader.h"
#include "framework-bridge/bridge.h"
#include "framework-bridge/media_codec_mf.h"
#include "framework-bridge/media_extractor.h"
#include "test.h"
#include "vfs/vfs.h"

namespace media_test {

using namespace aa;
using bridge::media::CodecConfig;
using bridge::media::Container;
using bridge::media::DecodedBuffer;
using bridge::media::Decoder;
using bridge::media::Extractor;
using bridge::media::Format;
using bridge::media::FormatValue;
using bridge::media::MemorySource;
using bridge::media::Sample;
using bridge::media::SeekMode;
using Bytes = std::vector<uint8_t>;

inline Bytes read_file(const std::string& name) {
  std::ifstream in(std::string(AA_MEDIA_TEST_DIR) + "/" + name, std::ios::binary);
  return Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

inline std::unique_ptr<Extractor> open(Bytes bytes) {
  auto source = std::make_shared<MemorySource>(std::move(bytes));
  Container c;
  std::string error;
  if (!bridge::media::open_container(*source, c, &error)) return nullptr;
  return std::make_unique<Extractor>(source, std::move(c));
}

// What is not there.
constexpr int32_t kNone = -12345;

inline int64_t number(const Format& f, const char* key) {
  const FormatValue* v = f.find(key);
  return v ? v->number : kNone;
}
inline std::string text(const Format& f, const char* key) {
  const FormatValue* v = f.find(key);
  return v ? v->text : "(absent)";
}
inline Bytes buffer(const Format& f, const char* key) {
  const FormatValue* v = f.find(key);
  return v ? v->bytes : Bytes();
}

inline Bytes operator+(Bytes a, const Bytes& b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}
inline Bytes ascii(const std::string& s) { return Bytes(s.begin(), s.end()); }
inline Bytes be(uint64_t v, int bytes) {
  Bytes b;
  for (int i = bytes - 1; i >= 0; --i) b.push_back(uint8_t(v >> (8 * i)));
  return b;
}
inline uint32_t be32_at(const Bytes& b, size_t at) {
  return uint32_t(b[at]) << 24 | uint32_t(b[at + 1]) << 16 | uint32_t(b[at + 2]) << 8 | b[at + 3];
}
inline void set_be32(Bytes& b, size_t at, uint32_t v) {
  for (size_t i = 0; i < 4; ++i) b[at + i] = uint8_t(v >> (24 - 8 * i));
}
inline Bytes box(const char* type, const Bytes& body) { return be(body.size() + 8, 4) + ascii(type) + body; }
// Where the first box of that type is (its size field).
inline size_t find_box(const Bytes& file, const char* type, size_t from = 0) {
  const Bytes name = ascii(type);
  const auto it = std::search(file.begin() + long(from), file.end(), name.begin(), name.end());
  if (it == file.end() || it - file.begin() < 4) throw test::Failure(std::string("boîte absente : ") + type);
  return size_t(it - file.begin()) - 4;
}

struct Got {
  size_t track = 0;
  int64_t time_us = -1;
  bool sync = false;
  Bytes bytes;
};
inline std::optional<Got> current(Extractor& x) {
  const Sample* s = nullptr;
  Got g;
  if (x.current(&g.track, &s) != Extractor::Status::kOk) return std::nullopt;
  g.time_us = s->time_us;
  g.sync = s->sync;
  if (!bridge::media::read_sample(x.source(), x.container().tracks[g.track], *s, g.bytes)) return std::nullopt;
  return g;
}
inline std::vector<Got> drain(Extractor& x) {
  std::vector<Got> out;
  while (auto g = current(x)) {
    out.push_back(std::move(*g));
    if (x.advance() != Extractor::Status::kOk) break;
  }
  return out;
}
// The time of the sample a seek leads to; kNone at the end of the stream or on an error.
inline int64_t seek(Extractor& x, int64_t time_us, SeekMode mode) {
  x.seek_to(time_us, mode);
  const Sample* s = nullptr;
  if (x.current(nullptr, &s) != Extractor::Status::kOk) return kNone;
  return s->time_us;
}

struct Decoded {
  bool ok = true, ended = false;
  int formats = 0, buffers = 0, empty = 0;
  int32_t rate = 0, channels = 0;
  Bytes bytes;
  std::vector<int16_t> pcm;  // of 16-bit sound
  std::vector<int64_t> times;
  int32_t delay = kNone, padding = kNone;
};
inline void take(std::deque<DecodedBuffer>& out, Decoded& d) {
  for (const DecodedBuffer& b : out) {
    if (b.format_change) {
      d.formats++;
      d.rate = b.format.sample_rate, d.channels = b.format.channels;
      d.delay = b.format.encoder_delay.value_or(kNone), d.padding = b.format.encoder_padding.value_or(kNone);
      continue;
    }
    if (b.eos) d.ended = true;
    if (b.eos && b.data.empty()) continue;
    d.buffers++;
    if (b.data.empty()) d.empty++;
    d.times.push_back(b.pts_us);
    d.bytes.insert(d.bytes.end(), b.data.begin(), b.data.end());
    for (size_t i = 0; i + 1 < b.data.size(); i += 2) d.pcm.push_back(int16_t(b.data[i] | b.data[i + 1] << 8));
  }
  out.clear();
}
inline CodecConfig config_of(const Format& f) {
  CodecConfig c;
  c.mime = text(f, "mime");
  c.sample_rate = int32_t(number(f, "sample-rate"));
  c.channels = int32_t(number(f, "channel-count"));
  if (f.find("pcm-encoding")) c.pcm_encoding = int32_t(number(f, "pcm-encoding"));
  if (f.find("encoder-delay")) c.encoder_delay = int32_t(number(f, "encoder-delay"));
  if (f.find("encoder-padding")) c.encoder_padding = int32_t(number(f, "encoder-padding"));
  c.csd0 = buffer(f, "csd-0");
  c.csd1 = buffer(f, "csd-1");
  c.csd2 = buffer(f, "csd-2");
  return c;
}
// The selected track from where it stands, to its end.
inline Decoded play(Extractor& x, Decoder& decoder) {
  Decoded d;
  std::deque<DecodedBuffer> out;
  std::string error;
  while (auto g = current(x)) {
    d.ok = d.ok && decoder.queue(g->bytes, g->time_us, 0, out, &error);
    if (x.advance() != Extractor::Status::kOk) break;
  }
  d.ok = d.ok && decoder.queue({}, 0, bridge::media::kFlagEndOfStream, out, &error);
  if (!d.ok) std::printf("  %s\n", error.c_str());
  take(out, d);
  return d;
}
// A track of a file through its decoder.
inline Decoded play_file(Bytes file, size_t track = 0) {
  auto x = open(std::move(file));
  if (!x || !x->select_track(track)) throw test::Failure("fichier refusé");
  auto decoder = Decoder::create(config_of(x->container().tracks[track].format), nullptr);
  if (!decoder) throw test::Failure("pas de décodeur");
  return play(*x, *decoder);
}

// A channel against sin(2 pi 440 t): its amplitude, how many samples late it is, and what is left
// once that sine is taken away (root mean square, over the amplitude), in the frames [from, to[.
struct Fit {
  double amplitude = 0, late = 0, residue = 0;
};
inline Fit fit_sine(const std::vector<int16_t>& pcm, int rate, int channels, int channel, int from, int to) {
  const double w = 2 * 3.14159265358979323846 * 440 / rate;
  double ss = 0, cc = 0, sc = 0, xs = 0, xc = 0, xx = 0;
  for (int i = from; i < to; ++i) {
    const double x = pcm[size_t(i * channels + channel)], s = std::sin(w * i), c = std::cos(w * i);
    ss += s * s, cc += c * c, sc += s * c, xs += x * s, xc += x * c, xx += x * x;
  }
  const double det = ss * cc - sc * sc, a = (xs * cc - xc * sc) / det, b = (xc * ss - xs * sc) / det;
  Fit f;
  f.amplitude = std::hypot(a, b);
  f.late = -std::atan2(b, a) / w;
  f.residue = std::sqrt(std::max(0.0, xx - a * xs - b * xc) / (to - from)) / f.amplitude;
  return f;
}

inline bool skip_without(const char* mime) {
  std::string why;
  if (bridge::media::decoder_available(mime, &why)) return false;
  std::printf("  (%s : décodeur absent, test non exécuté : %s)\n", mime, why.c_str());
  return true;
}

// Milliseconds since `start`.
inline int64_t ms_since(std::chrono::steady_clock::time_point start) {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
}

// --- libmediandk ----------------------------------------------------------------------------------

// Calls a function of libmediandk as a library does: by its name, System V.
template <typename R, typename... A>
R ndk(const char* name, A... args) {
  void* p = bridge::platform_symbol(name);
  if (!p) throw test::Failure(std::string("symbole absent : ") + name);
  return reinterpret_cast<R(AA_SYSV*)(A...)>(p)(args...);
}

// A process of the shims whose /data holds the files written.
struct NdkProcess {
  std::filesystem::path dir =
      std::filesystem::temp_directory_path() / ("aa-media-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  vfs::Vfs vfs;

  NdkProcess() {
    std::filesystem::create_directories(dir);
    vfs.mount("/data", vfs::host_mount(dir, false));
    bionic::Process p;
    p.vfs = &vfs;
    p.log = [](int, std::string_view, std::string_view) {};
    bionic::attach(std::move(p));
  }
  ~NdkProcess() {
    bionic::attach({});
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
  }
  void write(const std::string& name, const Bytes& bytes) {
    std::ofstream(dir / name, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
  }
};

struct NdkBufferInfo {
  int32_t offset, size;
  int64_t time;
  uint32_t flags;
};

inline int32_t ndk_int(void* format, const char* key) {
  int32_t v = 0;
  if (!ndk<bool>("AMediaFormat_getInt32", format, key, &v)) return kNone;
  return v;
}

// Track 0 of /data/`name` through AMediaExtractor and AMediaCodec, by the synchronous calls.
inline Decoded ndk_play(const std::string& name, std::string* track_format = nullptr) {
  Decoded d;
  void* const none = nullptr;
  void* x = ndk<void*>("AMediaExtractor_new");
  const std::string path = "/data/" + name;
  CHECK_EQ(ndk<int32_t>("AMediaExtractor_setDataSource", x, path.c_str()), 0);
  void* format = ndk<void*>("AMediaExtractor_getTrackFormat", x, size_t(0));
  if (track_format) *track_format = ndk<const char*>("AMediaFormat_toString", format);
  const char* mime = nullptr;
  CHECK(ndk<bool>("AMediaFormat_getString", format, "mime", &mime));
  CHECK_EQ(ndk<int32_t>("AMediaExtractor_selectTrack", x, size_t(0)), 0);
  void* codec = ndk<void*>("AMediaCodec_createDecoderByType", mime);
  CHECK(codec != nullptr);
  CHECK_EQ(ndk<int32_t>("AMediaCodec_configure", codec, format, none, none, uint32_t(0)), 0);
  CHECK_EQ(ndk<int32_t>("AMediaCodec_start", codec), 0);
  bool fed = false;
  for (int round = 0; round < 100000 && !d.ended; ++round) {
    const int64_t in = fed ? -1 : ndk<int64_t>("AMediaCodec_dequeueInputBuffer", codec, int64_t(0));
    if (in >= 0) {
      size_t capacity = 0;
      uint8_t* data = ndk<uint8_t*>("AMediaCodec_getInputBuffer", codec, size_t(in), &capacity);
      const int64_t size = ndk<int64_t>("AMediaExtractor_readSampleData", x, data, capacity);
      const int64_t time = ndk<int64_t>("AMediaExtractor_getSampleTime", x);
      fed = size < 0;
      CHECK_EQ(ndk<int32_t>("AMediaCodec_queueInputBuffer", codec, size_t(in), int64_t(0), size_t(fed ? 0 : size), uint64_t(fed ? 0 : time),
                            uint32_t(fed ? bridge::media::kFlagEndOfStream : 0)),
               0);
      ndk<bool>("AMediaExtractor_advance", x);
    }
    NdkBufferInfo info{};
    const int64_t index = ndk<int64_t>("AMediaCodec_dequeueOutputBuffer", codec, &info, int64_t(0));
    if (index == -2) {  // AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED
      void* out = ndk<void*>("AMediaCodec_getOutputFormat", codec);
      d.formats++;
      d.rate = ndk_int(out, "sample-rate");
      d.channels = ndk_int(out, "channel-count");
      d.delay = ndk_int(out, "encoder-delay");
      d.padding = ndk_int(out, "encoder-padding");
      ndk<int32_t>("AMediaFormat_delete", out);
    } else if (index >= 0) {
      const uint8_t* data = ndk<uint8_t*>("AMediaCodec_getOutputBuffer", codec, size_t(index), static_cast<size_t*>(nullptr));
      d.ended = info.flags & bridge::media::kFlagEndOfStream;
      if (info.size > 0 || !d.ended) {
        d.buffers++;
        if (info.size == 0) d.empty++;
        d.times.push_back(info.time);
      }
      if (info.size > 0) d.bytes.insert(d.bytes.end(), data + info.offset, data + info.offset + info.size);
      for (int32_t i = 0; i + 1 < info.size; i += 2) d.pcm.push_back(int16_t(data[info.offset + i] | data[info.offset + i + 1] << 8));
      CHECK_EQ(ndk<int32_t>("AMediaCodec_releaseOutputBuffer", codec, size_t(index), false), 0);
    }
  }
  CHECK_EQ(ndk<int32_t>("AMediaCodec_stop", codec), 0);
  CHECK_EQ(ndk<int32_t>("AMediaCodec_delete", codec), 0);
  ndk<int32_t>("AMediaFormat_delete", format);
  CHECK_EQ(ndk<int32_t>("AMediaExtractor_delete", x), 0);
  return d;
}

}  // namespace media_test
