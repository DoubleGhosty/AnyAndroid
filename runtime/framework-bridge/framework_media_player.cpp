// android.media.MediaPlayer natives (android_media_MediaPlayer.cpp of android-17.0.0_r1) with the
// player in this process: libmedia's MediaPlayer state machine (mediaplayer.cpp) in front of what
// NuPlayer does for an audio file, decoded by media_decoder.h and played on a track of
// audio_flinger.h.
//
// - setDataSource (a path or file:// URI, a file descriptor with offset and length, or a
//   MediaDataSource read through its readAt) keeps the file's bytes: IDLE (or ERROR) to
//   INITIALIZED; a file that cannot be read gives the IOException of process_media_player_call
//   ("setDataSourceFD failed.: status=0x80000000").
// - prepare / prepareAsync decode it (WAV, Ogg Vorbis): MEDIA_SET_VIDEO_SIZE (0, 0) then
//   MEDIA_PREPARED, as NuPlayer reports an audio-only file; a format it cannot decode is
//   MEDIA_ERROR (MEDIA_ERROR_UNKNOWN, ERROR_UNSUPPORTED), which a synchronous prepare turns into
//   "Prepare failed.: status=0x1".
// - start, pause, stop, seekTo, getCurrentPosition, getDuration, isPlaying, setLooping and
//   setVolume follow the states of mediaplayer.cpp; NuPlayerDriver's MEDIA_STARTED, MEDIA_PAUSED,
//   MEDIA_STOPPED and MEDIA_SEEK_COMPLETE are posted; at the end MEDIA_PLAYBACK_COMPLETE comes
//   from the player's callback thread (a looping player goes on without it).
// - A call in the wrong state is MediaPlayer::notify(MEDIA_ERROR, INVALID_OPERATION): an error
//   event, and the error state (as the TimeProvider's getCurrentPosition on a new player shows
//   on every phone: "error (-38, 0)").
//
// Limits: audio only (no video, no subtitles), decoded whole at prepare; no MP3, AAC, Opus nor
// FLAC; no streaming (http), no DRM, no playback speed; more than two channels keep the first two.
//
// Handle table: 0x1134 (one entry per player, in MediaPlayer.mNativeContext).
#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "common/text.h"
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

// media_player_states of mediaplayer.h.
constexpr uint32_t kStateError = 0, kIdle = 1, kInitialized = 2, kPreparing = 4, kPrepared = 8, kStarted = 16,
                   kPaused = 32, kStopped = 64, kPlaybackComplete = 128;
// media_event_type of mediaplayer.h.
constexpr int32_t kMediaPrepared = 1, kMediaPlaybackComplete = 2, kMediaSeekComplete = 4, kMediaSetVideoSize = 5,
                  kMediaStarted = 6, kMediaPaused = 7, kMediaStopped = 8, kMediaError = 100;
// media_error_type, utils/Errors.h, media/stagefright/MediaErrors.h.
constexpr int32_t kMediaErrorUnknown = 1, kErrorUnsupported = -1010;
constexpr int32_t kOk = 0, kInvalidOperation = -38, kBadValue = -22;
constexpr uint32_t kUnknownError = 0x80000000u;

// libmedia's MediaPlayer with its player (mPlayer: a source was attached).
struct Player {
  std::mutex lock;
  rt::GlobalRef weak_this;
  uint32_t state = kIdle;
  bool has_player = false;  // mPlayer != 0
  int32_t audio_session = 0;
  int32_t stream_type = 3;  // AUDIO_STREAM_MUSIC
  bool loop = false;
  float volume[2] = {1, 1};
  std::vector<uint8_t> source;
  media::DecodedAudio audio;
  std::shared_ptr<audio::Track> track;
  bool at_eos = false;  // NuPlayerDriver's mAtEOS: start() plays again from the start
};

HandleTable<Player>& players() {
  static auto* t = new HandleTable<Player>(0x1134);  // never destroyed
  return *t;
}

rt::Field* context_field(Runtime& rt, rt::Object& o) {
  rt::Field* f = find_field(o.klass, "mNativeContext", "J");
  if (!f || f->is_static()) rt.throw_new("Ljava/lang/NoSuchFieldError;", "mNativeContext");
  return f;
}

int64_t get_context(Runtime& rt, Handle thiz) {
  rt::Object& o = *rt.object(thiz);
  rt::Field* f = context_field(rt, o);
  return int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32));
}

int64_t set_context(Runtime& rt, Handle thiz, int64_t v) {
  int64_t old = get_context(rt, thiz);
  rt::Object& o = *rt.object(thiz);
  rt::Field* f = context_field(rt, o);
  o.fields.at(f->slot) = uint32_t(uint64_t(v));
  o.fields.at(f->slot + 1) = uint32_t(uint64_t(v) >> 32);
  return old;
}

// getMediaPlayer, then the IllegalStateException of every native for a released player.
std::shared_ptr<Player> player(Runtime& rt, Handle thiz) {
  auto p = players().get(get_context(rt, thiz));
  if (!p) rt.throw_new("Ljava/lang/IllegalStateException;");
  return p;
}

void log_line(const std::string& line) {
  std::fwrite(line.data(), 1, line.size(), stderr);
  std::fflush(stderr);
}

void post_to_java(Runtime& rt, Handle weak, int32_t msg, int32_t ext1, int32_t ext2) {
  // JNIMediaPlayerListener::notify: an exception of the handler is logged and cleared.
  try {
    rt.call_static("Landroid/media/MediaPlayer;", "postEventFromNative", "(Ljava/lang/Object;IIILjava/lang/Object;)V",
                   {weak, uint32_t(msg), uint32_t(ext1), uint32_t(ext2), kNull});
  } catch (const rt::JavaThrow&) {
    log_line("W/MediaPlayerNative: An exception occurred while notifying an event.\n");
  }
}

// MediaPlayer::notify: the state changes it implies, then the event to the Java listener.
// `sync_prepare`: an error during a synchronous prepare is not sent (prepare returns it).
void notify(Runtime& rt, Player& p, int32_t msg, int32_t ext1, int32_t ext2, bool sync_prepare = false) {
  Handle weak;
  bool send = true;
  {
    std::lock_guard<std::mutex> guard(p.lock);
    // Allows calls from JNI in idle state to notify errors.
    if (!(msg == kMediaError && p.state == kIdle) && !p.has_player) return;
    switch (msg) {
      case kMediaPrepared:
        p.state = kPrepared;
        break;
      case kMediaPlaybackComplete:
        if (!p.loop) p.state = kPlaybackComplete;
        break;
      case kMediaError:
        log_line("E/MediaPlayerNative: error (" + std::to_string(ext1) + ", " + std::to_string(ext2) + ")\n");
        p.state = kStateError;
        if (sync_prepare) send = false;
        break;
      default:
        break;
    }
    weak = p.weak_this.get();
  }
  if (send) post_to_java(rt, weak, msg, ext1, ext2);
}

// process_media_player_call without an exception: a status other than OK is an error event.
void report(Runtime& rt, Player& p, int32_t status) {
  if (status != kOk) notify(rt, p, kMediaError, status, 0);
}

// process_media_player_call with an exception.
void raise(Runtime& rt, int32_t status, const char* exception, const char* message) {
  if (status == kOk) return;
  if (status == kInvalidOperation) rt.throw_new("Ljava/lang/IllegalStateException;");
  if (status == kBadValue) rt.throw_new("Ljava/lang/IllegalArgumentException;");
  char msg[256];
  std::snprintf(msg, sizeof msg, "%s: status=0x%X", message, uint32_t(status));
  rt.throw_new(exception, msg);
}

// The player's callback thread: the end of a track becomes MEDIA_PLAYBACK_COMPLETE.
struct Callbacks {
  std::mutex lock;
  std::condition_variable wake;
  std::deque<std::weak_ptr<Player>> pending;
  bool started = false;
  Runtime* rt = nullptr;
};

Callbacks& callbacks() {
  static auto* c = new Callbacks();
  return *c;
}

void callback_loop() {
  Callbacks& c = callbacks();
  while (true) {
    std::weak_ptr<Player> next;
    {
      std::unique_lock<std::mutex> guard(c.lock);
      c.wake.wait(guard, [&] { return !c.pending.empty(); });
      next = c.pending.front();
      c.pending.pop_front();
    }
    auto p = next.lock();
    if (!p) continue;
    std::shared_ptr<audio::Track> track;
    {
      std::lock_guard<std::mutex> guard(p->lock);
      track = p->track;
    }
    if (!track) continue;
    bool ended = false;
    for (const auto& ev : track->take_events()) {
      if (ev.kind == audio::TrackEvent::Kind::kBufferEnd) ended = true;
    }
    if (!ended) continue;
    {
      std::lock_guard<std::mutex> guard(p->lock);
      if (p->state != kStarted || p->track != track) continue;
      p->at_eos = true;
    }
    Runtime::Scope scope(*c.rt, "MediaPlayerCallback");
    notify(*c.rt, *p, kMediaPlaybackComplete, 0, 0);
  }
}

void listen(Runtime& rt, const std::shared_ptr<Player>& p, const std::shared_ptr<audio::Track>& track) {
  Callbacks& c = callbacks();
  {
    std::lock_guard<std::mutex> guard(c.lock);
    c.rt = &rt;
    if (!c.started) {
      c.started = true;
      std::thread(callback_loop).detach();
    }
  }
  std::weak_ptr<Player> weak = p;
  track->set_event_listener([weak] {
    Callbacks& cb = callbacks();
    {
      std::lock_guard<std::mutex> guard(cb.lock);
      cb.pending.push_back(weak);
    }
    cb.wake.notify_one();
  });
}

void drop_track_locked(Player& p) {
  if (p.track) audio::release_track(p.track);
  p.track.reset();
}

// MediaPlayer::attachNewPlayer: a source only in the idle or error state.
int32_t attach(Player& p, std::vector<uint8_t> bytes) {
  std::lock_guard<std::mutex> guard(p.lock);
  if (!(p.state == kIdle || p.state == kStateError)) return kInvalidOperation;
  drop_track_locked(p);
  p.source = std::move(bytes);
  p.has_player = true;
  p.state = kInitialized;
  p.at_eos = false;
  return kOk;
}

// NuPlayer's prepare for an audio file: decoded, then a static track holds it.
int32_t prepare(Runtime& rt, const std::shared_ptr<Player>& p, bool sync) {
  {
    std::lock_guard<std::mutex> guard(p->lock);
    if (!p->has_player || !(p->state & (kInitialized | kStopped))) return kInvalidOperation;
    p->state = kPreparing;
  }
  media::DecodedAudio decoded;
  std::string why;
  bool ok = media::decode(p->source, decoded, &why);
  if (ok && decoded.frames() == 0) {
    ok = false;
    why = "aucun échantillon";
  }
  if (!ok) {
    log_line("E/NuPlayer: " + why + "\n");
    notify(rt, *p, kMediaError, kMediaErrorUnknown, kErrorUnsupported, sync);
    return kMediaErrorUnknown;
  }
  // More than two channels: the first two (the mixer is stereo).
  if (decoded.channels > 2) {
    std::vector<int16_t> stereo(decoded.frames() * 2);
    for (size_t f = 0; f < decoded.frames(); f++) {
      stereo[f * 2] = decoded.pcm[f * decoded.channels];
      stereo[f * 2 + 1] = decoded.pcm[f * decoded.channels + 1];
    }
    decoded.pcm = std::move(stereo);
    decoded.channels = 2;
  }
  audio::TrackParams params;
  params.sample_rate = decoded.sample_rate;
  params.channels = decoded.channels;
  params.format = audio::Format::kPcm16;
  params.frame_count = decoded.frames();
  params.is_static = true;
  auto track = audio::create_track(params);
  track->write(reinterpret_cast<const uint8_t*>(decoded.pcm.data()), decoded.pcm.size() * sizeof(int16_t));
  {
    std::lock_guard<std::mutex> guard(p->lock);
    drop_track_locked(*p);
    p->audio = std::move(decoded);
    p->audio.pcm.clear();  // the track has the samples
    p->audio.pcm.shrink_to_fit();
    p->track = track;
    p->at_eos = false;
    track->set_volume(p->volume[0], p->volume[1]);
  }
  listen(rt, p, track);
  notify(rt, *p, kMediaSetVideoSize, 0, 0);
  notify(rt, *p, kMediaPrepared, 0, 0);
  return kOk;
}

int64_t duration_ms(const Player& p, const audio::Track& t) {
  return int64_t(t.params().frame_count) * 1000 / int64_t(t.params().sample_rate);
}

// Reads `path` (a path or file:// URI) from the device's file system.
bool read_path(const std::string& uri, std::vector<uint8_t>& out) {
  std::string path = uri;
  if (path.rfind("file://", 0) == 0) path = path.substr(7);
  if (path.empty() || path[0] != '/') return false;
  try {
    out = libcore_vfs().read_file(path, 256u << 20);
    return true;
  } catch (const vfs::VfsError&) {
    return false;
  }
}

// Reads `length` bytes from `offset` of a descriptor (all of it to the end for a huge length).
bool read_fd(int32_t fd, int64_t offset, int64_t length, std::vector<uint8_t>& out) {
  try {
    vfs::Vfs& v = libcore_vfs();
    out.clear();
    std::vector<uint8_t> chunk(1 << 16);
    uint64_t at = uint64_t(offset);
    uint64_t left = length < 0 ? UINT64_MAX : uint64_t(length);
    while (left > 0) {
      size_t want = size_t(std::min<uint64_t>(chunk.size(), left));
      size_t n = v.pread(fd, std::span<uint8_t>(chunk.data(), want), at);
      if (n == 0) break;
      out.insert(out.end(), chunk.begin(), chunk.begin() + long(n));
      at += n;
      left -= n;
      if (out.size() > (256u << 20)) return false;
    }
    return !out.empty();
  } catch (const vfs::VfsError&) {
    return false;
  }
}

void release(Runtime& rt, Handle thiz) {
  int64_t old = set_context(rt, thiz, 0);
  if (auto p = players().get(old)) {
    std::lock_guard<std::mutex> guard(p->lock);
    drop_track_locked(*p);
    p->has_player = false;
  }
  if (old != 0) players().remove(old);
}

}  // namespace

void register_framework_media_player(rt::NativeRegistry& r) {
  const char* mp = "Landroid/media/MediaPlayer;";
  // Field and method ids of the class: nothing to look up here.
  r.bind(mp, "native_init", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  // android_media_MediaCodec.cpp's native_init looks up its JNI fields and methods: nothing to
  // do. Making a codec (native_setup) is not supported yet.
  r.bind("Landroid/media/MediaCodec;", "native_init", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; },
         rt::ApiStatus::kPartial, "classe initialisée ; pas encore de codec (native_setup)");
  // native_setup (android_media_MediaCodec.cpp) on a device without codec (no codec2 or OMX
  // component): JMediaCodec::initCheck reports NAME_NOT_FOUND, thrown as IllegalArgumentException.
  r.bind("Landroid/media/MediaCodec;", "native_setup", "(Ljava/lang/String;ZZII)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(1) == rt::kNull) rt.throw_new("Ljava/lang/NullPointerException;", "No codec name specified");
    rt.throw_new("Ljava/lang/IllegalArgumentException;",
                 "Failed to initialize " + rt.string_utf8(a.h(1)) + ", error 0xfffffffe (NAME_NOT_FOUND)");
  }, rt::ApiStatus::kPartial, "aucun codec (NAME_NOT_FOUND)");
  // A MediaCodec never set up has no native context to free.
  r.bind("Landroid/media/MediaCodec;", "native_finalize", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  // MediaPlayer's constructor: AUDIO_SESSION_ALLOCATE (0) gets a new session of AudioFlinger.
  r.bind(mp, "native_setup", "(Ljava/lang/Object;Landroid/os/Parcel;I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = std::make_shared<Player>();
    p->weak_this = rt::GlobalRef(rt, a.h(1));
    p->audio_session = a.i32(3) > 0 ? a.i32(3) : audio::new_unique_id(audio::kUseSession);
    int64_t old = set_context(rt, a.h(0), players().add(std::move(p)));
    if (old != 0) players().remove(old);
    return 0;
  });
  r.bind(mp, "_release", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    release(rt, a.h(0));
    return 0;
  });
  r.bind(mp, "native_finalize", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    release(rt, a.h(0));
    return 0;
  });
  // MediaPlayer::reset_l: back to idle, the player gone.
  r.bind(mp, "_reset", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    std::lock_guard<std::mutex> l(p->lock);
    p->loop = false;
    drop_track_locked(*p);
    p->source.clear();
    p->has_player = false;
    p->state = kIdle;
    p->at_eos = false;
    return 0;
  });
  r.bind(mp, "getAudioSessionId", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    std::lock_guard<std::mutex> l(p->lock);
    return rt::ret_int(p->audio_session);
  });
  r.bind(mp, "native_setAudioSessionId", "(I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    std::lock_guard<std::mutex> l(p->lock);
    if (p->state != kIdle) rt.throw_new("Ljava/lang/IllegalStateException;");
    p->audio_session = a.i32(1);
    return 0;
  });

  // --- Sources --------------------------------------------------------------------------------
  r.bind(mp, "nativeSetDataSource",
         "(Landroid/os/IBinder;Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;)V",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           auto p = player(rt, a.h(0));
           if (a.h(2) == kNull) rt.throw_new("Ljava/lang/IllegalArgumentException;");
           std::vector<uint8_t> bytes;
           if (!read_path(text::utf16_to_utf8(a.str(2)), bytes)) {
             raise(rt, int32_t(kUnknownError), "Ljava/io/IOException;", "setDataSource failed.");
           }
           raise(rt, attach(*p, std::move(bytes)), "Ljava/io/IOException;", "setDataSource failed.");
           return 0;
         });
  r.bind(mp, "_setDataSource", "(Ljava/io/FileDescriptor;JJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    if (a.h(1) == kNull) rt.throw_new("Ljava/lang/IllegalArgumentException;");
    std::vector<uint8_t> bytes;
    if (!read_fd(fd_of(rt, a.h(1)), a.i64(2), a.i64(4), bytes)) {
      raise(rt, int32_t(kUnknownError), "Ljava/io/IOException;", "setDataSourceFD failed.");
    }
    raise(rt, attach(*p, std::move(bytes)), "Ljava/io/IOException;", "setDataSourceFD failed.");
    return 0;
  });
  // JMediaDataSource: the application's MediaDataSource, read through getSize and readAt.
  r.bind(mp, "_setDataSource", "(Landroid/media/MediaDataSource;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    Handle source = a.h(1);
    if (source == kNull) rt.throw_new("Ljava/lang/IllegalArgumentException;");
    int64_t size = int64_t(rt.call_virtual(source, "getSize", "()J"));
    std::vector<uint8_t> bytes;
    if (size > 0 && size <= (256 << 20)) {
      Handle buffer = rt.new_array("[B", 65536);
      rt::GlobalRef keep(rt, buffer);
      while (int64_t(bytes.size()) < size) {
        uint64_t at = bytes.size();
        int32_t want = int32_t(std::min<int64_t>(65536, size - int64_t(at)));
        int32_t n = int32_t(rt.call_virtual(source, "readAt", "(J[BII)I",
                                            {uint32_t(at), uint32_t(at >> 32), buffer, 0u, uint32_t(want)}));
        if (n <= 0) break;
        const auto& data = rt.array(buffer, "byte[]").data;
        bytes.insert(bytes.end(), data.begin(), data.begin() + n);
      }
    }
    if (bytes.empty()) raise(rt, int32_t(kUnknownError), "Ljava/lang/RuntimeException;", "setDataSourceCallback failed.");
    raise(rt, attach(*p, std::move(bytes)), "Ljava/lang/RuntimeException;", "setDataSourceCallback failed.");
    return 0;
  });
  r.bind(mp, "_setVideoSurface", "(Landroid/view/Surface;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    player(rt, a.h(0));
    return 0;
  });

  // --- Preparation ----------------------------------------------------------------------------
  r.bind(mp, "_prepare", "(Landroid/os/Parcel;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    raise(rt, prepare(rt, p, true), "Ljava/io/IOException;", "Prepare failed.");
    return rt::ret_int(kOk);
  });
  r.bind(mp, "_prepareAsync", "(Landroid/os/Parcel;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    {
      std::lock_guard<std::mutex> guard(p->lock);
      if (!p->has_player || !(p->state & (kInitialized | kStopped))) {
        rt.throw_new("Ljava/lang/IllegalStateException;");
      }
    }
    prepare(rt, p, false);  // its outcome comes as MEDIA_PREPARED or MEDIA_ERROR
    return rt::ret_int(kOk);
  });

  // --- Playback -------------------------------------------------------------------------------
  r.bind(mp, "_start", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    int32_t status = kOk;
    bool started = false;
    {
      std::lock_guard<std::mutex> guard(p->lock);
      if (p->state & kStarted) {
        // already playing
      } else if (p->has_player && p->track && (p->state & (kPrepared | kPlaybackComplete | kPaused))) {
        if (p->at_eos) p->track->seek(0);  // NuPlayerDriver: from the start after the end
        p->at_eos = false;
        uint32_t frames = uint32_t(p->track->params().frame_count);
        p->track->set_loop(0, frames, p->loop ? -1 : 0);
        p->track->set_volume(p->volume[0], p->volume[1]);
        p->track->start();
        p->state = kStarted;
        started = true;
      } else {
        status = kInvalidOperation;
      }
    }
    if (started) notify(rt, *p, kMediaStarted, 0, 0);
    report(rt, *p, status);
    return 0;
  });
  r.bind(mp, "_pause", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    int32_t status = kOk;
    bool paused = false;
    {
      std::lock_guard<std::mutex> guard(p->lock);
      if (p->state & (kPaused | kPlaybackComplete)) {
        // nothing to do
      } else if (p->has_player && (p->state & kStarted)) {
        p->track->pause();
        p->state = kPaused;
        paused = true;
      } else {
        status = kInvalidOperation;
      }
    }
    if (paused) notify(rt, *p, kMediaPaused, 0, 0);
    report(rt, *p, status);
    return 0;
  });
  r.bind(mp, "_stop", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    int32_t status = kOk;
    bool stopped = false;
    {
      std::lock_guard<std::mutex> guard(p->lock);
      if (p->state & kStopped) {
        // nothing to do
      } else if (p->has_player && (p->state & (kStarted | kPrepared | kPaused | kPlaybackComplete))) {
        drop_track_locked(*p);  // prepare again to play
        p->state = kStopped;
        stopped = true;
      } else {
        status = kInvalidOperation;
      }
    }
    if (stopped) notify(rt, *p, kMediaStopped, 0, 0);
    report(rt, *p, status);
    return 0;
  });
  r.bind(mp, "isPlaying", "()Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    std::lock_guard<std::mutex> guard(p->lock);
    return rt::ret_bool(p->has_player && p->state == kStarted && !p->at_eos);
  });
  r.bind(mp, "_seekTo", "(JI)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    int64_t msec = a.i64(1);
    int32_t status = kOk;
    bool seeked = false;
    {
      std::lock_guard<std::mutex> guard(p->lock);
      if (p->has_player && p->track && (p->state & (kStarted | kPrepared | kPaused | kPlaybackComplete))) {
        int64_t duration = duration_ms(*p, *p->track);
        msec = std::clamp<int64_t>(msec, 0, duration);
        p->track->seek(uint32_t(msec * int64_t(p->track->params().sample_rate) / 1000));
        p->at_eos = false;
        seeked = true;
      } else {
        status = kInvalidOperation;
      }
    }
    if (seeked) notify(rt, *p, kMediaSeekComplete, 0, 0);
    report(rt, *p, status);
    return 0;
  });
  // MediaPlayer::getCurrentPosition: INVALID_OPERATION without a player (the error event).
  r.bind(mp, "getCurrentPosition", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    int32_t msec = 0;
    int32_t status = kOk;
    {
      std::lock_guard<std::mutex> guard(p->lock);
      if (!p->has_player) {
        status = kInvalidOperation;
      } else if (p->track) {
        const auto& params = p->track->params();
        uint32_t frame = p->at_eos ? uint32_t(params.frame_count) : p->track->cursor();
        msec = int32_t(int64_t(frame) * 1000 / int64_t(params.sample_rate));
      }
    }
    report(rt, *p, status);
    return rt::ret_int(msec);
  });
  r.bind(mp, "getDuration", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    int32_t msec = 0;
    int32_t status = kOk;
    {
      std::lock_guard<std::mutex> guard(p->lock);
      bool valid = p->state & (kPrepared | kStarted | kPaused | kStopped | kPlaybackComplete);
      if (!p->has_player || !valid) {
        status = kInvalidOperation;
      } else if (p->track) {
        msec = int32_t(duration_ms(*p, *p->track));
      } else {
        msec = -1;  // stopped: no duration until prepared again
      }
    }
    report(rt, *p, status);
    return rt::ret_int(msec);
  });
  r.bind(mp, "setLooping", "(Z)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    std::lock_guard<std::mutex> guard(p->lock);
    p->loop = a.z(1);
    if (p->track) p->track->set_loop(0, uint32_t(p->track->params().frame_count), p->loop ? -1 : 0);
    return 0;
  });
  r.bind(mp, "isLooping", "()Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    std::lock_guard<std::mutex> guard(p->lock);
    return rt::ret_bool(p->loop);
  });
  r.bind(mp, "_setVolume", "(FF)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    std::lock_guard<std::mutex> guard(p->lock);
    p->volume[0] = a.f32(1);
    p->volume[1] = a.f32(2);
    if (p->track) p->track->set_volume(p->volume[0], p->volume[1]);
    return 0;
  });
  r.bind(mp, "_setAudioStreamType", "(I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    std::lock_guard<std::mutex> guard(p->lock);
    p->stream_type = a.i32(1);
    return 0;
  });
  r.bind(mp, "_getAudioStreamType", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    std::lock_guard<std::mutex> guard(p->lock);
    return rt::ret_int(p->stream_type);
  });
  r.bind(mp, "getVideoWidth", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    player(rt, a.h(0));
    return rt::ret_int(0);
  });
  r.bind(mp, "getVideoHeight", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    player(rt, a.h(0));
    return rt::ret_int(0);
  });
  // MediaPlayer::setParameter (audio attributes...), invoke (track info...): accepted, nothing
  // to report (no in-band tracks besides the audio).
  r.bind(mp, "setParameter", "(ILandroid/os/Parcel;)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    player(rt, a.h(0));
    return rt::ret_bool(true);
  });
  r.bind(mp, "native_invoke", "(Landroid/os/Parcel;Landroid/os/Parcel;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    player(rt, a.h(0));
    return rt::ret_int(kOk);
  });
  r.bind(mp, "native_getMetadata", "(ZZLandroid/os/Parcel;)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    player(rt, a.h(0));
    return rt::ret_bool(false);
  });
  r.bind(mp, "native_setMetadataFilter", "(Landroid/os/Parcel;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    player(rt, a.h(0));
    return rt::ret_int(kOk);
  });
  r.bind(mp, "attachAuxEffect", "(I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    player(rt, a.h(0));
    return 0;
  });
  r.bind(mp, "_setAuxEffectSendLevel", "(F)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    player(rt, a.h(0));
    return 0;
  });
  r.bind(mp, "setNextMediaPlayer", "(Landroid/media/MediaPlayer;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    player(rt, a.h(0));
    return 0;
  });
  r.bind(mp, "_notifyAt", "(J)V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(mp, "native_enableDeviceCallback", "(Z)V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(mp, "native_setOutputDevice", "(I)Z", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_bool(true); });
  r.bind(mp, "native_getRoutedDeviceIds", "()[I",
         [](Runtime& rt, NativeArgs&) -> uint64_t { return rt::ret_obj(rt.new_array("[I", 0)); });
}

}  // namespace aa::bridge
