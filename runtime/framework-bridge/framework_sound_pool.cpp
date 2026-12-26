// android.media.SoundPool natives (media/jni/soundpool of android-17.0.0_r1: android_media_SoundPool,
// SoundManager, Sound, StreamManager, Stream) on media_decoder.h and the tracks of audio_flinger.h.
//
// - _load reads the file (descriptor, offset, length) at once and decodes it on a thread of its
//   own (SoundDecoder); at most 1 MB of 16-bit PCM is kept (Sound's kDefaultHeapSize); a sound
//   of more than 192000 Hz or 12 channels is refused (BAD_VALUE). Then SAMPLE_LOADED (1) with the
//   sound id and the status goes to SoundPool.postEventFromNative, as SoundManager::notify does.
//   Sound ids start at 1 (mNextSoundID).
// - _play checks its arguments as SoundPool::play (volumes outside [0, 1] become 1, the rate is
//   clamped to [0.125, 8], a priority below 0 or a loop below -1 is refused), needs a READY
//   sound, and takes a stream as StreamManager::queueForPlay: a free one while fewer than
//   maxStreams play, else the playing stream of lowest priority not above the new one (stopped),
//   else none (0). A stream is a static track at the sound's rate times the playback rate, looping
//   `loop` more times (-1: for ever). Stream ids count from 1.
// - pause, resume, stop, setVolume, setRate, setLoop, setPriority act on a stream; autoPause and
//   autoResume on the streams that were playing; mute silences them all; unload forgets a sound.
//
// Limits: WAV, Ogg Vorbis, MP3, FLAC and AAC (M4A, ADTS) only (media_decoder.h); more than two channels
// keep the first two; stream ids are sequential (StreamMap's perfect hash gives other numbers).
//
// Handle table: 0x113F (one entry per SoundPool, in SoundPool.mNativeContext).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "framework-bridge/audio_flinger.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/media_bridge.h"
#include "framework-bridge/media_decoder.h"
#include "vfs/vfs.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

constexpr int32_t kSampleLoaded = 1;  // SoundPoolEvent::SAMPLE_LOADED
constexpr int32_t kNoError = 0, kBadValue = -22, kUnknownError = int32_t(0x80000000u);
constexpr size_t kMaxSoundBytes = 1024 * 1024;  // Sound's kDefaultHeapSize
constexpr uint32_t kMaxSampleRate = 192000, kMaxChannels = 12;

struct Sound {
  enum class State { kLoading, kReady, kError };
  State state = State::kLoading;
  uint32_t rate = 0, channels = 0;
  std::vector<int16_t> pcm;
};

struct Stream {
  int32_t id = 0;
  int32_t sound = 0;
  int32_t priority = 0;
  float volume[2] = {1, 1};
  float rate = 1;
  uint32_t sound_rate = 0;
  bool paused = false, auto_paused = false;
  std::shared_ptr<audio::Track> track;
};

struct Pool {
  std::mutex lock;
  Runtime* rt = nullptr;
  rt::GlobalRef self;
  int32_t max_streams = 1;
  int32_t next_sound = 0, next_stream = 0;
  bool muted = false;
  bool released = false;
  std::map<int32_t, std::shared_ptr<Sound>> sounds;
  std::vector<Stream> streams;
};

HandleTable<Pool>& pools() {
  static auto* t = new HandleTable<Pool>(0x113F);  // never destroyed
  return *t;
}

int64_t context(Runtime& rt, Handle thiz) {
  rt::Object& o = rt.nonnull(thiz, "SoundPool");
  rt::Field* f = find_field(o.klass, "mNativeContext", "J");
  if (!f || f->is_static()) rt.throw_new("Ljava/lang/NoSuchFieldError;", "mNativeContext");
  return int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32));
}

void set_context(Runtime& rt, Handle thiz, int64_t v) {
  rt::Object& o = rt.nonnull(thiz, "SoundPool");
  rt::Field* f = find_field(o.klass, "mNativeContext", "J");
  if (!f || f->is_static()) rt.throw_new("Ljava/lang/NoSuchFieldError;", "mNativeContext");
  o.fields.at(f->slot) = uint32_t(uint64_t(v));
  o.fields.at(f->slot + 1) = uint32_t(uint64_t(v) >> 32);
}

// getSoundPool: null after release (the natives then do nothing).
std::shared_ptr<Pool> pool(Runtime& rt, Handle thiz) { return pools().get(context(rt, thiz)); }

// Streams whose sound ended (no loop left) are free again (Stream::stop after the track's end).
void reap_locked(Pool& p) {
  for (auto it = p.streams.begin(); it != p.streams.end();) {
    bool ended = false;
    for (const auto& ev : it->track->take_events()) {
      if (ev.kind == audio::TrackEvent::Kind::kBufferEnd) ended = true;
    }
    if (ended) {
      audio::release_track(it->track);
      it = p.streams.erase(it);
    } else {
      ++it;
    }
  }
}

Stream* find_stream_locked(Pool& p, int32_t id) {
  for (Stream& s : p.streams) {
    if (s.id == id) return &s;
  }
  return nullptr;
}

void apply_volume_locked(Pool& p, Stream& s) {
  s.track->set_volume(p.muted ? 0.f : s.volume[0], p.muted ? 0.f : s.volume[1]);
}

void stop_locked(Pool& p, int32_t id) {
  for (auto it = p.streams.begin(); it != p.streams.end(); ++it) {
    if (it->id == id) {
      audio::release_track(it->track);
      p.streams.erase(it);
      return;
    }
  }
}

// SoundDecoder::run then SoundManager::notify(SAMPLE_LOADED).
void decode_and_notify(std::weak_ptr<Pool> weak, int32_t id, std::shared_ptr<Sound> sound, std::vector<uint8_t> bytes) {
  media::DecodedAudio audio;
  std::string why;
  int32_t status = kNoError;
  if (bytes.empty() || !media::decode(bytes, audio, &why) || audio.frames() == 0) {
    status = kUnknownError;
  } else if (audio.sample_rate > kMaxSampleRate || audio.channels < 1 || audio.channels > kMaxChannels) {
    status = kBadValue;
  }
  if (status == kNoError && audio.channels > 2) {
    std::vector<int16_t> stereo(audio.frames() * 2);
    for (size_t f = 0; f < audio.frames(); f++) {
      stereo[f * 2] = audio.pcm[f * audio.channels];
      stereo[f * 2 + 1] = audio.pcm[f * audio.channels + 1];
    }
    audio.pcm = std::move(stereo);
    audio.channels = 2;
  }
  auto p = weak.lock();
  if (!p) return;
  Runtime* rt;
  Handle self;
  {
    std::lock_guard<std::mutex> guard(p->lock);
    if (status == kNoError) {
      size_t max_samples = kMaxSoundBytes / sizeof(int16_t);
      max_samples -= max_samples % audio.channels;
      if (audio.pcm.size() > max_samples) audio.pcm.resize(max_samples);  // the heap is full: a short sound
      sound->rate = audio.sample_rate;
      sound->channels = audio.channels;
      sound->pcm = std::move(audio.pcm);
      sound->state = Sound::State::kReady;
    } else {
      sound->state = Sound::State::kError;
    }
    if (p->released) return;
    rt = p->rt;
    self = p->self.get();
  }
  Runtime::Scope scope(*rt, "SoundPoolDecoder");
  try {
    rt->call_virtual(self, "postEventFromNative", "(IIILjava/lang/Object;)V",
                     {uint32_t(kSampleLoaded), uint32_t(id), uint32_t(status), kNull});
  } catch (const rt::JavaThrow&) {
    // android_media_callback: an exception of the handler is described and cleared.
  }
}

std::vector<uint8_t> read_fd(int32_t fd, int64_t offset, int64_t length) {
  std::vector<uint8_t> out;
  try {
    vfs::Vfs& v = libcore_vfs();
    std::vector<uint8_t> chunk(1 << 16);
    uint64_t at = uint64_t(std::max<int64_t>(offset, 0));
    uint64_t left = length <= 0 ? UINT64_MAX : uint64_t(length);
    while (left > 0 && out.size() < (64u << 20)) {
      size_t n = v.pread(fd, std::span<uint8_t>(chunk.data(), size_t(std::min<uint64_t>(chunk.size(), left))), at);
      if (n == 0) break;
      out.insert(out.end(), chunk.begin(), chunk.begin() + long(n));
      at += n;
      left -= n;
    }
  } catch (const vfs::VfsError&) {
    out.clear();
  }
  return out;
}

template <typename Fn>
uint64_t with_stream(Runtime& rt, NativeArgs& a, Fn fn) {
  auto p = pool(rt, a.h(0));
  if (!p) return 0;
  std::lock_guard<std::mutex> guard(p->lock);
  reap_locked(*p);
  if (Stream* s = find_stream_locked(*p, a.i32(1))) fn(*p, *s);
  return 0;
}

}  // namespace

void register_framework_sound_pool(rt::NativeRegistry& r) {
  const char* sp = "Landroid/media/SoundPool;";
  r.bind(sp, "native_setup", "(ILjava/lang/Object;Ljava/lang/String;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(2) == kNull) return rt::ret_int(-1);  // "invalid audio attributes"
    auto p = std::make_shared<Pool>();
    p->rt = &rt;
    p->self = rt::GlobalRef(rt, a.h(0));
    p->max_streams = std::max(1, a.i32(1));
    set_context(rt, a.h(0), pools().add(std::move(p)));
    return rt::ret_int(0);
  });
  r.bind(sp, "native_release", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int64_t h = context(rt, a.h(0));
    if (auto p = pools().get(h)) {
      std::lock_guard<std::mutex> guard(p->lock);
      p->released = true;
      for (Stream& s : p->streams) audio::release_track(s.track);
      p->streams.clear();
      p->self = rt::GlobalRef();
    }
    if (h != 0) pools().remove(h);
    set_context(rt, a.h(0), 0);
    return 0;
  });
  r.bind(sp, "_load", "(Ljava/io/FileDescriptor;JJI)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = pool(rt, a.h(0));
    if (!p || a.h(1) == kNull) return rt::ret_int(0);
    std::vector<uint8_t> bytes = read_fd(fd_of(rt, a.h(1)), a.i64(2), a.i64(4));
    auto sound = std::make_shared<Sound>();
    int32_t id;
    {
      std::lock_guard<std::mutex> guard(p->lock);
      do {
        p->next_sound = p->next_sound == INT32_MAX ? 1 : p->next_sound + 1;
      } while (p->sounds.count(p->next_sound));
      id = p->next_sound;
      p->sounds[id] = sound;
    }
    std::thread(decode_and_notify, std::weak_ptr<Pool>(p), id, sound, std::move(bytes)).detach();
    return rt::ret_int(id);
  });
  r.bind(sp, "unload", "(I)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = pool(rt, a.h(0));
    if (!p) return rt::ret_bool(false);
    std::lock_guard<std::mutex> guard(p->lock);
    return rt::ret_bool(p->sounds.erase(a.i32(1)) > 0);
  });
  r.bind(sp, "_play", "(IFFIIFI)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = pool(rt, a.h(0));
    if (!p) return rt::ret_int(0);
    int32_t sound_id = a.i32(1), priority = a.i32(4), loop = a.i32(5);
    float left = a.f32(2), right = a.f32(3), rate = a.f32(6);
    if (left != std::clamp(left, 0.f, 1.f) || right != std::clamp(right, 0.f, 1.f)) left = right = 1.f;
    rate = std::clamp(rate, 0.125f, 8.f);
    if (priority < 0 || loop < -1) return rt::ret_int(0);
    std::lock_guard<std::mutex> guard(p->lock);
    auto it = p->sounds.find(sound_id);
    if (it == p->sounds.end() || it->second->state != Sound::State::kReady) return rt::ret_int(0);
    const Sound& sound = *it->second;
    reap_locked(*p);
    if (int32_t(p->streams.size()) >= p->max_streams) {
      // StreamManager: the playing stream of lowest priority, not above the new one, is stopped.
      Stream* victim = nullptr;
      for (Stream& s : p->streams) {
        if (s.priority <= priority && (!victim || s.priority < victim->priority)) victim = &s;
      }
      if (!victim) return rt::ret_int(0);
      stop_locked(*p, victim->id);
    }
    Stream s;
    p->next_stream = p->next_stream == INT32_MAX ? 1 : p->next_stream + 1;
    s.id = p->next_stream;
    s.sound = sound_id;
    s.priority = priority;
    s.volume[0] = left;
    s.volume[1] = right;
    s.rate = rate;
    s.sound_rate = sound.rate;
    audio::TrackParams params;
    params.sample_rate = uint32_t(std::lround(double(sound.rate) * rate));
    params.channels = sound.channels;
    params.format = audio::Format::kPcm16;
    params.frame_count = sound.pcm.size() / sound.channels;
    params.is_static = true;
    s.track = audio::create_track(params);
    s.track->write(reinterpret_cast<const uint8_t*>(sound.pcm.data()), sound.pcm.size() * sizeof(int16_t));
    s.track->set_loop(0, uint32_t(params.frame_count), loop);
    apply_volume_locked(*p, s);
    s.track->start();
    p->streams.push_back(std::move(s));
    return rt::ret_int(p->next_stream);
  });
  r.bind(sp, "pause", "(I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return with_stream(rt, a, [](Pool&, Stream& s) {
      s.track->pause();
      s.paused = true;
      s.auto_paused = false;
    });
  });
  r.bind(sp, "resume", "(I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return with_stream(rt, a, [](Pool&, Stream& s) {
      if (!s.paused) return;
      s.track->start();
      s.paused = s.auto_paused = false;
    });
  });
  r.bind(sp, "stop", "(I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = pool(rt, a.h(0));
    if (!p) return 0;
    std::lock_guard<std::mutex> guard(p->lock);
    stop_locked(*p, a.i32(1));
    return 0;
  });
  r.bind(sp, "_setVolume", "(IFF)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    float left = a.f32(2), right = a.f32(3);
    return with_stream(rt, a, [left, right](Pool& p, Stream& s) {
      s.volume[0] = std::clamp(left, 0.f, 1.f);
      s.volume[1] = std::clamp(right, 0.f, 1.f);
      apply_volume_locked(p, s);
    });
  });
  r.bind(sp, "setRate", "(IF)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    float rate = std::clamp(a.f32(2), 0.125f, 8.f);
    return with_stream(rt, a, [rate](Pool&, Stream& s) {
      s.rate = rate;
      s.track->set_sample_rate(uint32_t(std::lround(double(s.sound_rate) * rate)));
    });
  });
  r.bind(sp, "setLoop", "(II)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int32_t loop = a.i32(2);
    return with_stream(rt, a, [loop](Pool&, Stream& s) {
      s.track->set_loop(0, uint32_t(s.track->params().frame_count), loop);
    });
  });
  r.bind(sp, "setPriority", "(II)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int32_t priority = a.i32(2);
    return with_stream(rt, a, [priority](Pool&, Stream& s) { s.priority = priority; });
  });
  r.bind(sp, "autoPause", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = pool(rt, a.h(0));
    if (!p) return 0;
    std::lock_guard<std::mutex> guard(p->lock);
    reap_locked(*p);
    for (Stream& s : p->streams) {
      if (s.paused) continue;
      s.track->pause();
      s.paused = s.auto_paused = true;
    }
    return 0;
  });
  r.bind(sp, "autoResume", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = pool(rt, a.h(0));
    if (!p) return 0;
    std::lock_guard<std::mutex> guard(p->lock);
    for (Stream& s : p->streams) {
      if (!s.auto_paused) continue;
      s.track->start();
      s.paused = s.auto_paused = false;
    }
    return 0;
  });
  r.bind(sp, "_mute", "(Z)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = pool(rt, a.h(0));
    if (!p) return 0;
    std::lock_guard<std::mutex> guard(p->lock);
    p->muted = a.z(1);
    for (Stream& s : p->streams) apply_volume_locked(*p, s);
    return 0;
  });
}

}  // namespace aa::bridge
