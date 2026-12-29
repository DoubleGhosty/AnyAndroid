// libmediandk for native code (framework-bridge/mediandk_native.cpp), called as a library calls it:
// by the names platform_symbol gives, System V. AMediaFormat's typed values and its text, the keys,
// AMediaExtractor on a descriptor's range, a path and an AMediaDataSource, AMediaCodec with its
// synchronous calls and with its callbacks (skipped where Media Foundation is missing, but for MP3).
// The media are those of tests/unit/test_media_extractor.cpp and test_media_mp3.cpp, with the values
// known there.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "bionic/bionic.h"
#include "elf/elf_loader.h"
#include "framework-bridge/bridge.h"
#include "framework-bridge/media_codec_mf.h"
#include "test.h"
#include "vfs/vfs.h"

using namespace aa;

namespace {

template <typename F>
F ndk(const char* name) {
  void* p = bridge::platform_symbol(name);
  if (!p) throw test::Failure(std::string("symbole absent : ") + name);
  return reinterpret_cast<F>(p);
}
template <typename F>
F libc(const char* name) {
  return reinterpret_cast<F>(bionic::lookup(name));
}
// Calls NAME(args) returning R, the parameters' types given.
#define NDK(R, name, ...) ndk<R(AA_SYSV*)(__VA_ARGS__)>(name)

constexpr int32_t kUnknown = -10000, kUnsupported = -10002, kInvalidParameter = -10004, kInvalidOperation = -10005;

const char* key(const char* name) { return *ndk<const char**>(name); }

std::vector<uint8_t> read_file(const char* name) {
  std::ifstream in(std::string(AA_MEDIA_TEST_DIR) + "/" + name, std::ios::binary);
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

uint32_t crc32(const uint8_t* data, size_t size) {
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
  }
  return ~crc;
}

bool skip_without(const char* mime) {
  std::string why;
  if (bridge::media::decoder_available(mime, &why)) return false;
  std::printf("  [SKIP] %s : %s\n", mime, why.c_str());
  return true;
}

// A process of the shims whose /data holds clip.mp4, tone.mp3, and décalé.bin: the clip after 1000 bytes and
// before 77 others, as in an APK.
struct Fixture {
  std::filesystem::path dir;
  vfs::Vfs vfs;
  std::mutex lock;
  std::vector<std::string> logs;
  std::vector<uint8_t> clip = read_file("testsrc2-sine440.mp4");

  Fixture() {
    dir = std::filesystem::temp_directory_path() / ("aa-mediandk-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "clip.mp4", std::ios::binary).write(reinterpret_cast<const char*>(clip.data()), std::streamsize(clip.size()));
    const std::vector<uint8_t> tone = read_file("sine440-info-id3.mp3");
    std::ofstream(dir / "tone.mp3", std::ios::binary).write(reinterpret_cast<const char*>(tone.data()), std::streamsize(tone.size()));
    std::ofstream range(dir / "range.bin", std::ios::binary);
    range << std::string(1000, 'a');
    range.write(reinterpret_cast<const char*>(clip.data()), std::streamsize(clip.size()));
    range << std::string(77, 'b');
    range.close();
    vfs.mount("/data", vfs::host_mount(dir, false));
    bionic::Process p;
    p.vfs = &vfs;
    p.log = [this](int, std::string_view tag, std::string_view message) {
      std::lock_guard<std::mutex> guard(lock);
      logs.push_back(std::string(tag) + ": " + std::string(message));
    };
    bionic::attach(std::move(p));
  }
  ~Fixture() {
    bionic::attach({});
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
  }
};

struct BufferInfo {
  int32_t offset, size;
  int64_t time;
  uint32_t flags;
};
struct Callbacks {
  void(AA_SYSV* input)(void*, void*, int32_t);
  void(AA_SYSV* output)(void*, void*, int32_t, BufferInfo*);
  void(AA_SYSV* format)(void*, void*, void*);
  void(AA_SYSV* error)(void*, void*, int32_t, int32_t, const char*);
};

std::string text_of(void* format) { return NDK(const char*, "AMediaFormat_toString", void*)(format); }
void delete_format(void* format) { NDK(int32_t, "AMediaFormat_delete", void*)(format); }

// An extractor on the clip, one track selected, and its format.
struct Clip {
  void* extractor = NDK(void*, "AMediaExtractor_new")();
  void* format = nullptr;
  explicit Clip(size_t track, const char* path = "/data/clip.mp4") {
    CHECK_EQ(NDK(int32_t, "AMediaExtractor_setDataSource", void*, const char*)(extractor, path), 0);
    CHECK_EQ(NDK(int32_t, "AMediaExtractor_selectTrack", void*, size_t)(extractor, track), 0);
    format = NDK(void*, "AMediaExtractor_getTrackFormat", void*, size_t)(extractor, track);
  }
  ~Clip() {
    delete_format(format);
    NDK(int32_t, "AMediaExtractor_delete", void*)(extractor);
  }
  // The next sample into the codec's buffer, *status what queueInputBuffer answers; true once the
  // end of the stream is queued. It checks nothing itself: callbacks use it, on a native thread.
  bool feed(void* codec, size_t index, int32_t* status) {
    size_t capacity = 0;
    uint8_t* buffer = NDK(uint8_t*, "AMediaCodec_getInputBuffer", void*, size_t, size_t*)(codec, index, &capacity);
    *status = kUnknown;
    if (!buffer) return false;
    const int64_t size = NDK(int64_t, "AMediaExtractor_readSampleData", void*, uint8_t*, size_t)(extractor, buffer, capacity);
    const int64_t time = NDK(int64_t, "AMediaExtractor_getSampleTime", void*)(extractor);
    *status = NDK(int32_t, "AMediaCodec_queueInputBuffer", void*, size_t, int64_t, size_t, uint64_t, uint32_t)(
        codec, index, 0, size < 0 ? 0 : size_t(size), size < 0 ? 0 : uint64_t(time), size < 0 ? 4 : 0);
    NDK(bool, "AMediaExtractor_advance", void*)(extractor);
    return size < 0;
  }
  bool feed(void* codec, size_t index) {
    int32_t status = 0;
    const bool ended = feed(codec, index, &status);
    CHECK_EQ(status, 0);
    return ended;
  }
};

// What the callbacks saw.
struct Heard {
  Clip* clip = nullptr;
  std::mutex lock;
  std::condition_variable changed;
  bool fed = false, ended = false;
  size_t samples = 0;
  int formats = 0, errors = 0, inputs = 0;
  std::thread::id thread;

  bool wait_end() {
    std::unique_lock<std::mutex> guard(lock);
    return changed.wait_for(guard, std::chrono::seconds(60), [this] { return ended; });
  }
};
void AA_SYSV on_input(void* codec, void* data, int32_t index) {
  auto* h = static_cast<Heard*>(data);
  h->inputs++;
  h->thread = std::this_thread::get_id();
  if (h->fed) return;
  int32_t status = 0;
  h->fed = h->clip->feed(codec, size_t(index), &status);
  if (status != 0) h->errors++;
}
void AA_SYSV on_output(void* codec, void* data, int32_t index, BufferInfo* info) {
  auto* h = static_cast<Heard*>(data);
  size_t size = 0;
  if (NDK(uint8_t*, "AMediaCodec_getOutputBuffer", void*, size_t, size_t*)(codec, size_t(index), &size) == nullptr) h->errors++;
  if (size != size_t(info->size) || info->offset != 0) h->errors++;
  if (NDK(int32_t, "AMediaCodec_releaseOutputBuffer", void*, size_t, bool)(codec, size_t(index), false) != 0) h->errors++;
  std::lock_guard<std::mutex> guard(h->lock);
  h->samples += size / 2;
  if (info->flags & 4) h->ended = true;
  h->changed.notify_all();
}
void AA_SYSV on_format(void*, void* data, void* format) {
  static_cast<Heard*>(data)->formats++;
  delete_format(format);
}
void AA_SYSV on_error(void*, void* data, int32_t, int32_t, const char*) { static_cast<Heard*>(data)->errors++; }

}  // namespace

// AMessage's values: a getter finds a value of its own type only; the text of toString.
TEST(mediandk_format) {
  void* f = NDK(void*, "AMediaFormat_new")();
  CHECK_EQ(text_of(f), std::string("}"));
  NDK(void, "AMediaFormat_setString", void*, const char*, const char*)(f, key("AMEDIAFORMAT_KEY_MIME"), "video/avc");
  NDK(void, "AMediaFormat_setInt32", void*, const char*, int32_t)(f, "width", 80);
  NDK(void, "AMediaFormat_setInt64", void*, const char*, int64_t)(f, "durationUs", int64_t(5) << 32);
  NDK(void, "AMediaFormat_setSize", void*, const char*, size_t)(f, "n", 7);
  NDK(void, "AMediaFormat_setFloat", void*, const char*, float)(f, "f", 1.5f);
  NDK(void, "AMediaFormat_setDouble", void*, const char*, double)(f, "d", -0.25);
  NDK(void, "AMediaFormat_setRect", void*, const char*, int32_t, int32_t, int32_t, int32_t)(f, "crop", 1, 2, 78, 57);
  const uint8_t csd[] = {0, 0, 1, 0x67};
  NDK(void, "AMediaFormat_setBuffer", void*, const char*, const void*, size_t)(f, "csd-0", csd, 4);
  const std::string all =
      "mime: string(video/avc), width: int32(80), durationUs: int64(21474836480), n: size_t(7), f: float(1.500000), "
      "d: double(-0.250000), crop: Rect(1, 2, 78, 57), csd-0: data}";
  CHECK_EQ(text_of(f), all);

  auto int32 = NDK(bool, "AMediaFormat_getInt32", void*, const char*, int32_t*);
  auto int64 = NDK(bool, "AMediaFormat_getInt64", void*, const char*, int64_t*);
  int32_t i = -1;
  int64_t l = -1;
  float x = 0;
  double d = 0;
  size_t n = 0;
  CHECK(int32(f, "width", &i));
  CHECK_EQ(i, 80);
  i = -1;
  CHECK(!int32(f, "durationUs", &i));
  CHECK(!int32(f, "height", &i));
  CHECK_EQ(i, -1);
  CHECK(!int64(f, "width", &l));
  CHECK(int64(f, "durationUs", &l));
  CHECK_EQ(l, int64_t(5) << 32);
  CHECK(!int64(f, "n", &l));
  CHECK(NDK(bool, "AMediaFormat_getSize", void*, const char*, size_t*)(f, "n", &n));
  CHECK_EQ(n, size_t(7));
  CHECK(NDK(bool, "AMediaFormat_getFloat", void*, const char*, float*)(f, "f", &x));
  CHECK(x == 1.5f);
  CHECK(NDK(bool, "AMediaFormat_getDouble", void*, const char*, double*)(f, "d", &d));
  CHECK(d == -0.25);
  CHECK(!NDK(bool, "AMediaFormat_getDouble", void*, const char*, double*)(f, "f", &d));
  int32_t r[4] = {};
  CHECK(NDK(bool, "AMediaFormat_getRect", void*, const char*, int32_t*, int32_t*, int32_t*, int32_t*)(f, "crop", r, r + 1, r + 2, r + 3));
  CHECK(r[0] == 1 && r[1] == 2 && r[2] == 78 && r[3] == 57);
  const void* bytes = nullptr;
  CHECK(NDK(bool, "AMediaFormat_getBuffer", void*, const char*, const void**, size_t*)(f, "csd-0", &bytes, &n));
  CHECK(n == 4 && std::memcmp(bytes, csd, 4) == 0);

  // A string stays readable until the next getString of its key, even once replaced.
  auto string = NDK(bool, "AMediaFormat_getString", void*, const char*, const char**);
  const char *mime = nullptr, *other = nullptr;
  CHECK(string(f, "mime", &mime));
  NDK(void, "AMediaFormat_setString", void*, const char*, const char*)(f, "mime", "audio/raw");
  NDK(void, "AMediaFormat_setString", void*, const char*, const char*)(f, "language", "fr");
  CHECK(string(f, "language", &other));
  CHECK_EQ(std::string(mime), std::string("video/avc"));
  CHECK(!string(f, "width", &other));

  void* copy = NDK(void*, "AMediaFormat_new")();
  auto copy_to = NDK(int32_t, "AMediaFormat_copy", void*, void*);
  NDK(void, "AMediaFormat_setInt32", void*, const char*, int32_t)(copy, "effacé", 1);
  CHECK_EQ(copy_to(copy, f), 0);
  CHECK_EQ(text_of(copy), text_of(f));
  CHECK_EQ(copy_to(copy, nullptr), kInvalidParameter);
  CHECK_EQ(copy_to(nullptr, f), kInvalidParameter);
  NDK(void, "AMediaFormat_clear", void*)(f);
  CHECK_EQ(text_of(f), std::string("}"));
  CHECK(int32(copy, "width", &i));
  delete_format(copy);
  delete_format(f);
}

// The keys whose value is not their name's (NdkMediaFormat.cpp), among the others.
TEST(mediandk_keys) {
  const std::pair<const char*, const char*> kKeys[] = {
      {"AMEDIAFORMAT_KEY_MIME", "mime"},
      {"AMEDIAFORMAT_KEY_BIT_RATE", "bitrate"},
      {"AMEDIAFORMAT_KEY_BITRATE_MODE", "bitrate-mode"},
      {"AMEDIAFORMAT_KEY_DURATION", "durationUs"},
      {"AMEDIAFORMAT_KEY_TIME_US", "timeUs"},
      {"AMEDIAFORMAT_KEY_ROTATION", "rotation-degrees"},
      {"AMEDIAFORMAT_KEY_DISPLAY_CROP", "crop"},
      {"AMEDIAFORMAT_KEY_AAC_MAX_OUTPUT_CHANNEL_COUNT", "aac-max-output-channel_count"},
      {"AMEDIAFORMAT_KEY_I_FRAME_INTERVAL", "i-frame-interval"},
      {"AMEDIAFORMAT_KEY_CSD_0", "csd-0"},
      {"AMEDIAFORMAT_VIDEO_QP_B_MAX", "video-qp-b-max"},
      {"AMEDIACODEC_KEY_REQUEST_SYNC_FRAME", "request-sync"},
  };
  for (const auto& [name, value] : kKeys) CHECK_EQ(std::string(key(name)), std::string(value));
  CHECK(bridge::platform_symbol("AMediaCrypto_new") == nullptr);
  CHECK(bridge::platform_symbol("AMEDIAFORMAT_KEY_INCONNUE") == nullptr);
}

TEST(mediandk_extractor) {
  Fixture fx;
  auto create = NDK(void*, "AMediaExtractor_new");
  auto destroy = NDK(int32_t, "AMediaExtractor_delete", void*);
  auto count = NDK(size_t, "AMediaExtractor_getTrackCount", void*);
  auto track_format = NDK(void*, "AMediaExtractor_getTrackFormat", void*, size_t);
  auto select = NDK(int32_t, "AMediaExtractor_selectTrack", void*, size_t);
  auto read = NDK(int64_t, "AMediaExtractor_readSampleData", void*, uint8_t*, size_t);
  auto size_of = NDK(int64_t, "AMediaExtractor_getSampleSize", void*);
  auto time_of = NDK(int64_t, "AMediaExtractor_getSampleTime", void*);
  auto flags_of = NDK(uint32_t, "AMediaExtractor_getSampleFlags", void*);
  auto track_of = NDK(int32_t, "AMediaExtractor_getSampleTrackIndex", void*);
  auto advance = NDK(bool, "AMediaExtractor_advance", void*);
  auto set_fd = NDK(int32_t, "AMediaExtractor_setDataSourceFd", void*, int, int64_t, int64_t);

  // No source yet.
  void* x = create();
  uint8_t buffer[4096];
  CHECK_EQ(count(x), size_t(0));
  CHECK_EQ(select(x, 0), kUnknown);
  CHECK_EQ(read(x, buffer, sizeof buffer), int64_t(-1));
  CHECK(!advance(x));
  void* none = track_format(x, 0);
  CHECK_EQ(text_of(none), std::string("}"));
  delete_format(none);

  // A descriptor's range; the extractor keeps its own descriptor.
  const int fd = libc<int(AA_SYSV*)(const char*, int, ...)>("open")("/data/range.bin", 0);
  CHECK(fd >= 0);
  CHECK_EQ(set_fd(x, fd, 1000, int64_t(fx.clip.size())), 0);
  CHECK_EQ(set_fd(x, fd, 1000, int64_t(fx.clip.size())), kUnknown);  // one source only
  libc<int(AA_SYSV*)(int)>("close")(fd);
  CHECK_EQ(set_fd(x, fd, 0, 10), kUnknown);
  CHECK_EQ(count(x), size_t(2));
  void* video = track_format(x, 0);
  int32_t width = 0;
  CHECK(NDK(bool, "AMediaFormat_getInt32", void*, const char*, int32_t*)(video, key("AMEDIAFORMAT_KEY_WIDTH"), &width));
  CHECK_EQ(width, 80);
  delete_format(video);
  CHECK_EQ(select(x, 2), kUnknown);
  CHECK_EQ(select(x, 0), 0);
  CHECK_EQ(track_of(x), 0);
  CHECK_EQ(time_of(x), int64_t(0));
  CHECK_EQ(flags_of(x), 1u);
  const int64_t first = size_of(x);
  CHECK(first > 0 && first <= int64_t(sizeof buffer));
  CHECK_EQ(read(x, buffer, size_t(first) - 1), int64_t(-1));  // too small
  CHECK_EQ(read(x, buffer, sizeof buffer), first);
  CHECK(buffer[0] == 0 && buffer[1] == 0 && buffer[2] == 0 && buffer[3] == 1);  // Annex B
  void* sample = NDK(void*, "AMediaFormat_new")();
  auto sample_format = NDK(int32_t, "AMediaExtractor_getSampleFormat", void*, void*);
  CHECK_EQ(sample_format(x, sample), 0);
  CHECK(text_of(sample).rfind("track-index: int32(0), mime: string(video/avc), sample-file-offset: int64(", 0) == 0);
  CHECK_EQ(sample_format(x, nullptr), kInvalidParameter);
  int samples = 1;
  while (advance(x)) ++samples;
  CHECK_EQ(samples, 5);
  CHECK_EQ(size_of(x), int64_t(-1));
  CHECK_EQ(time_of(x), int64_t(-1));
  CHECK_EQ(flags_of(x), uint32_t(-1));
  CHECK_EQ(track_of(x), -1);
  CHECK_EQ(sample_format(x, sample), kUnknown);
  delete_format(sample);
  CHECK_EQ(NDK(int32_t, "AMediaExtractor_seekTo", void*, int64_t, int32_t)(x, 0, 0), 0);
  CHECK_EQ(size_of(x), first);
  destroy(x);

  // Paths and addresses.
  auto set_path = NDK(int32_t, "AMediaExtractor_setDataSource", void*, const char*);
  x = create();
  CHECK_EQ(set_path(x, "/data/absent.mp4"), kUnknown);
  CHECK_EQ(set_path(x, "https://example.com/a.mp4"), kUnsupported);
  CHECK_EQ(set_path(x, "file:///data/clip.mp4"), 0);
  CHECK_EQ(count(x), size_t(2));
  destroy(x);

  // The application's source, in reads of at most 100 bytes.
  static std::vector<uint8_t>* memory = nullptr;
  static int closed = 0;
  memory = &fx.clip;
  int token = 0;
  int64_t(AA_SYSV * read_at)(void*, int64_t, void*, size_t) = [](void*, int64_t offset, void* out, size_t size) AA_SYSV -> int64_t {
    if (offset < 0 || size_t(offset) >= memory->size()) return -1;
    size = std::min({size, memory->size() - size_t(offset), size_t(100)});
    std::memcpy(out, memory->data() + offset, size);
    return int64_t(size);
  };
  int64_t(AA_SYSV * get_size)(void*) = [](void*) AA_SYSV -> int64_t { return int64_t(memory->size()); };
  void(AA_SYSV * close_source)(void*) = [](void*) AA_SYSV { ++closed; };
  void* source = NDK(void*, "AMediaDataSource_new")();
  NDK(void, "AMediaDataSource_setUserdata", void*, void*)(source, &token);
  NDK(void, "AMediaDataSource_setReadAt", void*, void*)(source, reinterpret_cast<void*>(read_at));
  NDK(void, "AMediaDataSource_setGetSize", void*, void*)(source, reinterpret_cast<void*>(get_size));
  NDK(void, "AMediaDataSource_setClose", void*, void*)(source, reinterpret_cast<void*>(close_source));
  x = create();
  CHECK_EQ(NDK(int32_t, "AMediaExtractor_setDataSourceCustom", void*, void*)(x, source), 0);
  CHECK_EQ(select(x, 0), 0);
  CHECK_EQ(size_of(x), first);
  destroy(x);
  NDK(void, "AMediaDataSource_close", void*)(source);
  CHECK_EQ(closed, 1);
  NDK(void, "AMediaDataSource_delete", void*)(source);
}

// The synchronous calls: states, timeouts, the pictures.
TEST(mediandk_codec_synchronous) {
  Fixture fx;
  auto by_type = NDK(void*, "AMediaCodec_createDecoderByType", const char*);
  CHECK(by_type("video/x-inconnu") == nullptr);
  CHECK(NDK(void*, "AMediaCodec_createEncoderByType", const char*)("video/x-vnd.on2.vp9") == nullptr);
  CHECK(NDK(void*, "AMediaMuxer_new", int, int32_t)(3, 0) == nullptr);
  if (skip_without("video/avc")) return;
  Clip clip(0);
  void* codec = by_type("VIDEO/AVC");
  CHECK(codec != nullptr);
  char* name = nullptr;
  CHECK_EQ(NDK(int32_t, "AMediaCodec_getName", void*, char**)(codec, &name), 0);
  CHECK_EQ(std::string(name), std::string("c2.android.avc.decoder"));
  void* same = NDK(void*, "AMediaCodec_createCodecByName", const char*)(name);
  CHECK(same != nullptr);
  NDK(int32_t, "AMediaCodec_delete", void*)(same);
  NDK(void, "AMediaCodec_releaseName", void*, char*)(codec, name);

  auto configure = NDK(int32_t, "AMediaCodec_configure", void*, void*, void*, void*, uint32_t);
  auto start = NDK(int32_t, "AMediaCodec_start", void*);
  auto dequeue_input = NDK(int64_t, "AMediaCodec_dequeueInputBuffer", void*, int64_t);
  auto dequeue_output = NDK(int64_t, "AMediaCodec_dequeueOutputBuffer", void*, BufferInfo*, int64_t);
  auto release = NDK(int32_t, "AMediaCodec_releaseOutputBuffer", void*, size_t, bool);
  BufferInfo info{};
  CHECK_EQ(start(codec), kUnknown);  // not configured
  CHECK_EQ(dequeue_input(codec, 0), int64_t(kUnknown));
  CHECK_EQ(configure(codec, clip.format, nullptr, nullptr, 1), kUnknown);  // an encoder's flag
  CHECK_EQ(configure(codec, nullptr, nullptr, nullptr, 0), kInvalidParameter);
  CHECK_EQ(configure(codec, clip.format, nullptr, nullptr, 0), 0);
  CHECK_EQ(configure(codec, clip.format, nullptr, nullptr, 0), kUnknown);
  CHECK_EQ(start(codec), 0);
  // Configured without a window (samples/native-video has one): there is none to change.
  CHECK_EQ(NDK(int32_t, "AMediaCodec_setOutputSurface", void*, void*)(codec, nullptr), kUnknown);
  CHECK_EQ(NDK(int32_t, "AMediaCodec_signalEndOfInputStream", void*)(codec), kInvalidOperation);

  // Nothing decoded: the timeout passes, and only then.
  CHECK_EQ(dequeue_output(codec, &info, 0), int64_t(-1));
  auto before = std::chrono::steady_clock::now();
  CHECK_EQ(dequeue_output(codec, &info, 50000), int64_t(-1));
  CHECK(std::chrono::steady_clock::now() - before >= std::chrono::milliseconds(49));

  // Four input buffers, then none until another thread gives one back.
  int64_t held[4];
  for (int64_t& i : held) CHECK((i = dequeue_input(codec, 0)) >= 0);
  CHECK_EQ(dequeue_input(codec, 0), int64_t(-1));
  bool fed = false;
  int32_t queued = -1;
  std::thread other([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    fed = clip.feed(codec, size_t(held[0]), &queued);
  });
  CHECK_EQ(dequeue_input(codec, -1), held[0]);
  other.join();
  CHECK_EQ(queued, 0);
  CHECK_EQ(NDK(int32_t, "AMediaCodec_queueInputBuffer", void*, size_t, int64_t, size_t, uint64_t, uint32_t)(codec, 99, 0, 0, 0, 0), kUnknown);
  CHECK_EQ(release(codec, 0, false), kUnknown);  // not the application's
  for (int64_t i : {held[1], held[2], held[3], held[0]}) {
    if (!fed) fed = clip.feed(codec, size_t(i));
  }

  int pictures = 0, formats = 0;
  uint32_t first = 0;
  int64_t last = -1;
  for (int turns = 0; turns < 1000; ++turns) {
    if (!fed) {
      const int64_t i = dequeue_input(codec, 1000);
      if (i >= 0) fed = clip.feed(codec, size_t(i));
    }
    const int64_t i = dequeue_output(codec, &info, 1000);
    if (i == -2) {
      void* f = NDK(void*, "AMediaCodec_getOutputFormat", void*)(codec);
      CHECK_EQ(text_of(f), std::string("mime: string(video/raw), width: int32(80), height: int32(60), stride: int32(80), slice-height: int32(60), "
                                       "color-format: int32(19), crop: Rect(0, 0, 79, 59), rotation-degrees: int32(0)}"));
      delete_format(f);
      ++formats;
    }
    if (i < 0) continue;
    size_t size = 0;
    uint8_t* data = NDK(uint8_t*, "AMediaCodec_getOutputBuffer", void*, size_t, size_t*)(codec, size_t(i), &size);
    CHECK(data != nullptr);
    CHECK_EQ(size, size_t(info.size));
    if (size) {
      if (pictures++ == 0) first = crc32(data, size);
      last = info.time;
    }
    CHECK_EQ(release(codec, size_t(i), false), 0);
    if (info.flags & 4) break;
  }
  CHECK((info.flags & 4) != 0);
  CHECK_EQ(pictures, 5);
  CHECK(formats >= 1);
  CHECK_EQ(first, 0x26f85dc8u);
  CHECK_EQ(last, int64_t(400000));

  // A flush gives every buffer back; a synchronous codec goes on.
  CHECK_EQ(NDK(int32_t, "AMediaCodec_flush", void*)(codec), 0);
  for (int64_t& i : held) CHECK((i = dequeue_input(codec, 0)) >= 0);
  CHECK_EQ(NDK(int32_t, "AMediaCodec_stop", void*)(codec), 0);
  CHECK(NDK(uint8_t*, "AMediaCodec_getInputBuffer", void*, size_t, size_t*)(codec, size_t(held[0]), nullptr) == nullptr);
  CHECK_EQ(configure(codec, clip.format, nullptr, nullptr, 0), 0);
  NDK(int32_t, "AMediaCodec_delete", void*)(codec);
}

// The callbacks: on a thread of the codec's, none after a stop or a flush; a stop forgets them.
TEST(mediandk_codec_asynchronous) {
  if (skip_without("audio/mp4a-latm")) return;
  Fixture fx;
  Clip clip(1);
  Heard heard;
  heard.clip = &clip;
  const Callbacks callbacks{&on_input, &on_output, &on_format, &on_error};
  void* codec = NDK(void*, "AMediaCodec_createDecoderByType", const char*)("audio/mp4a-latm");
  CHECK(codec != nullptr);
  auto set_callbacks = NDK(int32_t, "AMediaCodec_setAsyncNotifyCallback", void*, Callbacks, void*);
  auto configure = NDK(int32_t, "AMediaCodec_configure", void*, void*, void*, void*, uint32_t);
  auto start = NDK(int32_t, "AMediaCodec_start", void*);
  auto stop = NDK(int32_t, "AMediaCodec_stop", void*);
  auto flush = NDK(int32_t, "AMediaCodec_flush", void*);
  auto dequeue_input = NDK(int64_t, "AMediaCodec_dequeueInputBuffer", void*, int64_t);
  auto rewind = NDK(int32_t, "AMediaExtractor_seekTo", void*, int64_t, int32_t);
  CHECK_EQ(set_callbacks(codec, callbacks, &heard), 0);
  CHECK_EQ(configure(codec, clip.format, nullptr, nullptr, 0), 0);
  CHECK_EQ(start(codec), 0);
  CHECK_EQ(dequeue_input(codec, 0), int64_t(kUnknown));
  CHECK_EQ(set_callbacks(codec, callbacks, &heard), kUnknown);  // executing
  CHECK(heard.wait_end());
  CHECK_EQ(heard.samples, size_t(10240));
  CHECK(heard.formats >= 1);
  CHECK(heard.thread != std::this_thread::get_id());

  // After a flush nothing comes before the next start; then the stream plays again.
  CHECK_EQ(flush(codec), 0);
  const int inputs = heard.inputs;
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  CHECK_EQ(heard.inputs, inputs);
  heard.fed = heard.ended = false;
  heard.samples = 0;
  CHECK_EQ(rewind(clip.extractor, 0, 0), 0);
  CHECK_EQ(start(codec), 0);
  CHECK(heard.wait_end());
  CHECK_EQ(heard.samples, size_t(10240));
  CHECK_EQ(stop(codec), 0);
  CHECK_EQ(heard.errors, 0);

  // Stopped, the codec is synchronous until the callbacks are given again.
  const int stopped = heard.inputs;
  CHECK_EQ(configure(codec, clip.format, nullptr, nullptr, 0), 0);
  CHECK_EQ(start(codec), 0);
  CHECK(dequeue_input(codec, 0) >= 0);
  CHECK_EQ(stop(codec), 0);
  CHECK_EQ(heard.inputs, stopped);

  // Stopped or deleted while it calls back (what a callback then asks of the codec fails).
  for (int round = 0; round < 20; ++round) {
    heard.fed = heard.ended = false;
    rewind(clip.extractor, 0, 0);
    CHECK_EQ(set_callbacks(codec, callbacks, &heard), 0);
    CHECK_EQ(configure(codec, clip.format, nullptr, nullptr, 0), 0);
    CHECK_EQ(start(codec), 0);
    if (round % 4) std::this_thread::sleep_for(std::chrono::microseconds(300 * round));
    if (round == 19) break;
    CHECK_EQ(stop(codec), 0);
  }
  CHECK_EQ(NDK(int32_t, "AMediaCodec_delete", void*)(codec), 0);
}

// An MP3 file, extracted and decoded: LAME's delays reach the codec with the track's format, and come
// back in its output format; half a second of stereo sound is left.
TEST(mediandk_mp3) {
  Fixture fx;
  Clip clip(0, "/data/tone.mp3");
  CHECK_EQ(text_of(clip.format), std::string("mime: string(audio/mpeg), track-id: int32(1), durationUs: int64(548571), bitrate: int32(64000), "
                                             "channel-count: int32(2), sample-rate: int32(44100), encoder-delay: int32(576), encoder-padding: int32(1566)}"));
  auto rewind = NDK(int32_t, "AMediaExtractor_seekTo", void*, int64_t, int32_t);
  CHECK_EQ(rewind(clip.extractor, 100000, 0), 0);
  CHECK_EQ(NDK(int64_t, "AMediaExtractor_getSampleTime", void*)(clip.extractor), int64_t(100000));
  CHECK_EQ(NDK(int64_t, "AMediaExtractor_getSampleSize", void*)(clip.extractor), int64_t(209));
  CHECK_EQ(rewind(clip.extractor, 0, 0), 0);

  Heard heard;
  heard.clip = &clip;
  void* codec = NDK(void*, "AMediaCodec_createCodecByName", const char*)("OMX.google.mp3.decoder");
  CHECK(codec != nullptr);
  CHECK_EQ(NDK(int32_t, "AMediaCodec_setAsyncNotifyCallback", void*, Callbacks, void*)(codec, {&on_input, &on_output, &on_format, &on_error}, &heard), 0);
  CHECK_EQ(NDK(int32_t, "AMediaCodec_configure", void*, void*, void*, void*, uint32_t)(codec, clip.format, nullptr, nullptr, 0), 0);
  CHECK_EQ(NDK(int32_t, "AMediaCodec_start", void*)(codec), 0);
  CHECK(heard.wait_end());
  void* f = NDK(void*, "AMediaCodec_getOutputFormat", void*)(codec);
  int32_t delay = 0, padding = 0;
  auto get = NDK(bool, "AMediaFormat_getInt32", void*, const char*, int32_t*);
  CHECK(get(f, "encoder-delay", &delay));
  CHECK(get(f, "encoder-padding", &padding));
  CHECK_EQ(delay, 576);
  CHECK_EQ(padding, 1566);
  delete_format(f);
  CHECK_EQ(NDK(int32_t, "AMediaCodec_delete", void*)(codec), 0);
  CHECK_EQ(heard.errors, 0);
  CHECK_EQ(heard.formats, 1);
  CHECK_EQ(heard.samples, size_t(2 * 22050));
}

// What MediaCodec.cpp allows in each state, and once a buffer failed to decode: a raw AAC frame whose
// AudioSpecificConfig was never given.
TEST(mediandk_codec_states) {
  if (skip_without("audio/mp4a-latm")) return;
  Fixture fx;
  auto new_format = NDK(void*, "AMediaFormat_new");
  auto delete_format = NDK(int32_t, "AMediaFormat_delete", void*);
  auto set_int32 = NDK(void, "AMediaFormat_setInt32", void*, const char*, int32_t);
  auto configure = NDK(int32_t, "AMediaCodec_configure", void*, void*, void*, void*, uint32_t);
  auto start = NDK(int32_t, "AMediaCodec_start", void*);
  auto flush = NDK(int32_t, "AMediaCodec_flush", void*);
  auto parameters = NDK(int32_t, "AMediaCodec_setParameters", void*, void*);
  auto dequeue_input = NDK(int64_t, "AMediaCodec_dequeueInputBuffer", void*, int64_t);
  auto queue_input = NDK(int32_t, "AMediaCodec_queueInputBuffer", void*, size_t, int64_t, size_t, uint64_t, uint32_t);
  auto output_text = [&](void* codec) {
    void* f = NDK(void*, "AMediaCodec_getOutputFormat", void*)(codec);
    std::string text = NDK(const char*, "AMediaFormat_toString", void*)(f);
    delete_format(f);
    return text;
  };
  void* codec = NDK(void*, "AMediaCodec_createDecoderByType", const char*)("audio/mp4a-latm");
  CHECK(codec != nullptr);
  void* format = new_format();
  CHECK_EQ(parameters(codec, format), 0);  // from its creation on
  CHECK_EQ(flush(codec), kUnknown);
  const std::string none = output_text(codec);
  set_int32(format, "sample-rate", 44100);
  set_int32(format, "channel-count", 1);
  CHECK_EQ(configure(codec, format, nullptr, nullptr, 0), 0);
  CHECK_EQ(parameters(codec, format), 0);
  const std::string configured = output_text(codec);
  CHECK(configured != none);
  CHECK_EQ(start(codec), 0);
  const int64_t bad = dequeue_input(codec, 0), other = dequeue_input(codec, 0);
  CHECK(bad >= 0 && other >= 0);
  uint8_t* bytes = NDK(uint8_t*, "AMediaCodec_getInputBuffer", void*, size_t, size_t*)(codec, size_t(bad), nullptr);
  std::memset(bytes, 0x5A, 64);
  CHECK_EQ(queue_input(codec, size_t(bad), 0, 64, 0, 0), 0);
  CHECK_EQ(queue_input(codec, size_t(other), 0, 0, 0, 0), kUnknown);
  CHECK_EQ(dequeue_input(codec, 0), int64_t(kUnknown));
  CHECK_EQ(flush(codec), kUnknown);
  CHECK_EQ(output_text(codec), none);
  CHECK_EQ(parameters(codec, format), 0);
  CHECK_EQ(NDK(int32_t, "AMediaCodec_stop", void*)(codec), 0);
  CHECK_EQ(configure(codec, format, nullptr, nullptr, 0), 0);
  CHECK_EQ(output_text(codec), configured);
  delete_format(format);
  CHECK_EQ(NDK(int32_t, "AMediaCodec_delete", void*)(codec), 0);
}
