// android.media.MediaPlayer natives (android_media_MediaPlayer.cpp of android-17.0.0_r1) with the
// player in this process: libmedia's MediaPlayer state machine (mediaplayer.cpp) and NuPlayerDriver
// in front of what NuPlayer does. A file with a video track is played by file_player.h, decoded
// as it goes; an audio file is decoded by media_decoder.h and played on a track of audio_flinger.h.
//
// - setDataSource (a path or file:// URI, a file descriptor with offset and length, or a
//   MediaDataSource read through its readAt) keeps the file: IDLE (or ERROR) to INITIALIZED; one
//   that cannot be opened gives the IOException of process_media_player_call
//   ("setDataSourceFD failed.: status=0x80000000").
// - prepare / prepareAsync read a video file's tracks (MP4, Matroska, WebM), or decode an audio file
//   (WAV, Ogg, MP3, FLAC, Matroska, WebM, MP4/M4A and ADTS; Vorbis, Opus, MP3, FLAC and PCM, and AAC with
//   Media Foundation's decoder): MEDIA_SET_VIDEO_SIZE
//   ((0, 0) for an audio file) then MEDIA_PREPARED; a format it cannot decode is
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
// - setSurface and setDisplay, setVideoScalingMode, getVideoWidth and getVideoHeight, getTrackInfo
//   and getSelectedTrack (native_invoke).
//
// Limits: H.264 pictures only, and none without Media Foundation; an audio file is decoded whole
// at prepare; no AAC without Media Foundation; no streaming (http), no DRM, no
// subtitles, no other track than the first of each kind, no playback speed; more than two channels
// keep the first two.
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
#include <utility>
#include <vector>

#include "common/log.h"
#include "common/text.h"
#include "framework-bridge/audio_flinger.h"
#include "framework-bridge/file_player.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/media_bridge.h"
#include "framework-bridge/media_decoder.h"
#include "framework-bridge/media_extractor.h"
#include "framework-bridge/video_output.h"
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
                  kMediaStarted = 6, kMediaPaused = 7, kMediaStopped = 8, kMediaError = 100, kMediaInfo = 200;
constexpr int32_t kInfoRenderingStart = 3;  // media_info_type
// MediaPlayer.INVOKE_ID_*, and media_track_type.
constexpr int32_t kInvokeTrackInfo = 1, kInvokeSelectTrack = 4, kInvokeScalingMode = 6, kInvokeSelectedTrack = 7,
                  kInvokePlayerIid = 8;
constexpr int32_t kTrackUnknown = 0, kTrackVideo = 1, kTrackAudio = 2, kTrackTimedText = 3;
constexpr int32_t kScaleToFit = 1, kScaleToFitWithCropping = 2;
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
  std::shared_ptr<media::ByteSource> source;
  struct TrackInfo {
    int32_t type;
    std::string mime, language;
  };
  std::vector<TrackInfo> tracks;
  // A file with a video track: its player, and where its pictures go.
  std::shared_ptr<FilePlayer> file;
  uint32_t generation = 0;  // of `file`: the events of an older one are dropped
  std::shared_ptr<VideoOutput> output;
  int64_t surface = 0;  // the Surface's native object, with a reference; kept by reset, as the Java field is
  int32_t scaling_mode = kScaleToFit;
  int32_t video_width = 0, video_height = 0;
  // An audio file.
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
  aa::log::write_standard(2, line);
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
      case kMediaSetVideoSize:
        p.video_width = ext1, p.video_height = ext2;
        break;
      case kMediaInfo:
        log_line("W/MediaPlayerNative: info/warning (" + std::to_string(ext1) + ", " + std::to_string(ext2) + ")\n");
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
    Runtime::Scope scope(*c.rt, "MediaPlayerCallback");
    auto p = next.lock();  // gone before the lock is: maybe the last one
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

void drop_file_locked(Player& p) {
  p.file.reset();
  p.output.reset();
  ++p.generation;
}

// MediaPlayer::attachNewPlayer: a source only in the idle or error state.
int32_t attach(Player& p, std::shared_ptr<media::ByteSource> source) {
  std::lock_guard<std::mutex> guard(p.lock);
  if (!(p.state == kIdle || p.state == kStateError)) return kInvalidOperation;
  drop_track_locked(p);
  drop_file_locked(p);
  p.source = std::move(source);
  p.tracks.clear();
  p.video_width = p.video_height = 0;
  p.has_player = true;
  p.state = kInitialized;
  p.at_eos = false;
  return kOk;
}

// NuPlayer::performSetSurface: the player's pictures on the application's surface, or nowhere.
void show_on_surface_locked(Runtime& rt, Player& p) {
  if (!p.file) return;
  if (!p.surface) {
    p.output.reset();
    p.file->set_output(nullptr);
  } else if (!p.output || !p.output->set_surface(p.surface)) {
    VideoOutput::Options options;
    options.rotation = p.file->rotation();
    options.crop = p.scaling_mode == kScaleToFitWithCropping;
    p.output = VideoOutput::open(rt, p.surface, options);
    p.file->set_output(p.output);
  }
}

void set_surface(Runtime& rt, Player& p, int64_t surface) {
  if (surface && !retain_native_surface(surface)) surface = 0;
  int64_t old;
  {
    std::lock_guard<std::mutex> guard(p.lock);
    old = std::exchange(p.surface, surface);
    show_on_surface_locked(rt, p);
  }
  if (old) release_native_surface(old);
}

// The events of a file's player, for the generation it was made for.
FilePlayer::Listener file_listener(Runtime& rt, const std::shared_ptr<Player>& player, uint32_t generation) {
  return [&rt, weak = std::weak_ptr<Player>(player), generation](FilePlayer::Event event, int32_t a, int32_t b) {
    try {
      Runtime::Scope scope(rt, "NuPlayer");
      auto p = weak.lock();  // gone before the lock is: maybe the last one
      if (!p) return;
      {
        std::lock_guard<std::mutex> guard(p->lock);
        if (p->generation != generation) return;
        if (event == FilePlayer::Event::kComplete || event == FilePlayer::Event::kError) p->at_eos = true;
      }
      switch (event) {
        case FilePlayer::Event::kVideoSize: notify(rt, *p, kMediaSetVideoSize, a, b); break;
        case FilePlayer::Event::kStarted: notify(rt, *p, kMediaStarted, 0, 0); break;
        case FilePlayer::Event::kRenderingStart: notify(rt, *p, kMediaInfo, kInfoRenderingStart, 0); break;
        case FilePlayer::Event::kSeekComplete: notify(rt, *p, kMediaSeekComplete, 0, 0); break;
        case FilePlayer::Event::kComplete: notify(rt, *p, kMediaPlaybackComplete, 0, 0); break;
        case FilePlayer::Event::kInfo: notify(rt, *p, kMediaInfo, a, b); break;
        case FilePlayer::Event::kError: notify(rt, *p, kMediaError, a, b); break;
      }
    } catch (...) {  // the end of the runtime
    }
  };
}

// GenericSource::getTrackInfo.
std::vector<Player::TrackInfo> track_infos(const media::Container& container) {
  std::vector<Player::TrackInfo> out;
  for (const media::Track& t : container.tracks) {
    const int32_t type = t.mime.rfind("video/", 0) == 0   ? kTrackVideo
                         : t.mime.rfind("audio/", 0) == 0 ? kTrackAudio
                         : t.mime == "text/3gpp-tt"       ? kTrackTimedText
                                                          : kTrackUnknown;
    const media::FormatValue* language = t.format.find("language");
    out.push_back({type, t.mime, language ? language->text : "und"});
  }
  return out;
}

// NuPlayer's prepare: a video file's player is made, or an audio file is decoded and held by a
// static track.
int32_t prepare(Runtime& rt, const std::shared_ptr<Player>& p, bool sync) {
  std::shared_ptr<media::ByteSource> source;
  std::shared_ptr<FilePlayer> stopped;
  {
    std::lock_guard<std::mutex> guard(p->lock);
    if (!p->has_player || !(p->state & (kInitialized | kStopped))) return kInvalidOperation;
    p->state = kPreparing;
    source = p->source;
    stopped = p->file;
    p->at_eos = false;
  }
  if (stopped) {  // NuPlayerDriver::prepare_l: "this is really just paused. handle as seek to start"
    stopped->seek(0, 0, false);
    notify(rt, *p, kMediaPrepared, 0, 0);
    return kOk;
  }
  std::string why;
  media::Container container;
  const bool contained = media::open_container(*source, container, &why);
  if (contained) {
    auto infos = track_infos(container);
    std::lock_guard<std::mutex> guard(p->lock);
    p->tracks = std::move(infos);
  }
  if (contained && FilePlayer::takes(container)) {
    int32_t width = 0, height = 0;
    {
      std::lock_guard<std::mutex> guard(p->lock);
      drop_file_locked(*p);
      p->file = std::make_shared<FilePlayer>(source, std::move(container), file_listener(rt, p, p->generation));
      p->file->set_looping(p->loop);
      p->file->set_volume(p->volume[0], p->volume[1]);
      p->file->video_size(width, height);
      show_on_surface_locked(rt, *p);
    }
    notify(rt, *p, kMediaSetVideoSize, width, height);
    notify(rt, *p, kMediaPrepared, 0, 0);
    return kOk;
  }
  std::vector<uint8_t> bytes(size_t(std::min<uint64_t>(source->size(), 256u << 20)));
  bytes.resize(source->read_at(0, bytes));
  media::DecodedAudio decoded;
  bool ok = media::decode(bytes, decoded, &why);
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
    if (p->tracks.empty()) p->tracks.push_back({kTrackAudio, decoded.mime, "und"});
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

// NuPlayerDriver::getDuration, MediaPlayer::getDuration_l: -1 when the file does not say (a fragmented MP4).
int64_t to_duration_ms(int64_t us) { return us < 0 ? -1 : (us + 500) / 1000; }
// What the file says, else what was decoded of it.
int64_t duration_ms(const Player& p, const audio::Track& t) {
  if (p.audio.duration_us) return to_duration_ms(*p.audio.duration_us);
  return int64_t(t.params().frame_count) * 1000 / int64_t(t.params().sample_rate);
}

// A path or file:// URI of the device's file system; null when it cannot be read or is empty.
std::shared_ptr<media::ByteSource> path_source(const std::string& uri) {
  std::string path = uri;
  if (path.rfind("file://", 0) == 0) path = path.substr(7);
  if (path.empty() || path[0] != '/') return nullptr;
  int32_t fd = -1;
  try {
    fd = libcore_vfs().open(path, 0 /* O_RDONLY */, 0);
    auto source = file_source(fd, 0, INT64_MAX);
    return source->size() > 0 ? source : nullptr;
  } catch (const vfs::VfsError&) {
    if (fd >= 0) libcore_vfs().close(fd);
    return nullptr;
  }
}

// A range of a descriptor, which stays the application's; null when there is nothing to read.
std::shared_ptr<media::ByteSource> descriptor_source(int32_t fd, int64_t offset, int64_t length) {
  int32_t own = -1;
  try {
    own = libcore_vfs().dup(fd);
    auto source = file_source(own, offset, length < 0 ? INT64_MAX : length);
    return source->size() > 0 ? source : nullptr;
  } catch (const vfs::VfsError&) {
    if (own >= 0) libcore_vfs().close(own);
    return nullptr;
  }
}

// NuPlayerDriver::invoke, for what this player has; the request is read through its Java Parcel.
int32_t invoke(Runtime& rt, Player& p, Handle request, Handle reply) {
  rt.call_virtual(request, "setDataPosition", "(I)V", {0u});
  Handle token = rt.new_string_utf8("android.media.IMediaPlayer");
  rt::GlobalRef keep(rt, token);
  rt.call_virtual(request, "enforceInterface", "(Ljava/lang/String;)V", {token});
  auto read = [&] { return int32_t(rt.call_virtual(request, "readInt", "()I")); };
  auto write = [&](int32_t v) { rt.call_virtual(reply, "writeInt", "(I)V", {uint32_t(v)}); };
  auto write_string = [&](const std::string& v) {
    Handle text = rt.new_string_utf8(v);
    rt::GlobalRef held(rt, text);
    rt.call_virtual(reply, "writeString", "(Ljava/lang/String;)V", {text});
  };
  std::vector<Player::TrackInfo> tracks;
  {
    std::lock_guard<std::mutex> guard(p.lock);
    if (!p.has_player) return kInvalidOperation;
    tracks = p.tracks;
  }
  auto first_of = [&](int32_t type) {
    for (size_t i = 0; i < tracks.size(); ++i) {
      if (tracks[i].type == type && (type == kTrackVideo || type == kTrackAudio)) return int32_t(i);
    }
    return int32_t(-1);
  };
  switch (read()) {
    case kInvokeTrackInfo:
      write(int32_t(tracks.size()));
      for (const auto& t : tracks) {  // NuPlayer::writeTrackInfo
        write(2);
        write(t.type);
        write_string(t.mime);
        write_string(t.language);
        if (t.type == kTrackAudio) write(0);  // no haptic channels
      }
      return kOk;
    case kInvokeSelectedTrack:
      write(first_of(read()));
      return kOk;
    case kInvokeSelectTrack: {  // only the track already played
      const int32_t index = read();
      return index >= 0 && index == first_of(kTrackAudio) ? kOk : kInvalidOperation;
    }
    case kInvokeScalingMode: {
      const int32_t mode = read();
      if (mode != kScaleToFit && mode != kScaleToFitWithCropping) return kBadValue;
      std::lock_guard<std::mutex> guard(p.lock);
      p.scaling_mode = mode;
      if (p.output) p.output->set_crop(mode == kScaleToFitWithCropping);
      return kOk;
    }
    case kInvokePlayerIid:
      return kOk;
    default:
      return kInvalidOperation;
  }
}

void release(Runtime& rt, Handle thiz) {
  int64_t old = set_context(rt, thiz, 0);
  if (auto p = players().get(old)) {
    set_surface(rt, *p, 0);
    std::lock_guard<std::mutex> guard(p->lock);
    drop_track_locked(*p);
    drop_file_locked(*p);
    p->has_player = false;
  }
  if (old != 0) players().remove(old);
}

}  // namespace

void register_framework_media_player(rt::NativeRegistry& r) {
  const char* mp = "Landroid/media/MediaPlayer;";
  // Field and method ids of the class: nothing to look up here.
  r.bind(mp, "native_init", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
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
    drop_file_locked(*p);
    p->source.reset();
    p->tracks.clear();
    p->video_width = p->video_height = 0;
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
           auto source = path_source(text::utf16_to_utf8(a.str(2)));
           if (!source) raise(rt, int32_t(kUnknownError), "Ljava/io/IOException;", "setDataSource failed.");
           raise(rt, attach(*p, std::move(source)), "Ljava/io/IOException;", "setDataSource failed.");
           return 0;
         });
  r.bind(mp, "_setDataSource", "(Ljava/io/FileDescriptor;JJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    if (a.h(1) == kNull) rt.throw_new("Ljava/lang/IllegalArgumentException;");
    auto source = descriptor_source(fd_of(rt, a.h(1)), a.i64(2), a.i64(4));
    if (!source) raise(rt, int32_t(kUnknownError), "Ljava/io/IOException;", "setDataSourceFD failed.");
    raise(rt, attach(*p, std::move(source)), "Ljava/io/IOException;", "setDataSourceFD failed.");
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
    raise(rt, attach(*p, std::make_shared<media::MemorySource>(std::move(bytes))), "Ljava/lang/RuntimeException;",
          "setDataSourceCallback failed.");
    return 0;
  });
  r.bind(mp, "_setVideoSurface", "(Landroid/view/Surface;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    int64_t surface = 0;
    if (a.h(1) != kNull) {
      rt::Object& o = *rt.object(a.h(1));
      rt::Field* f = find_field(o.klass, "mNativeObject", "J");
      if (f) surface = int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32));
      if (!surface) rt.throw_new("Ljava/lang/IllegalArgumentException;", "The surface has been released");
    }
    set_surface(rt, *p, surface);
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
      } else if (p->has_player && p->file && (p->state & (kPrepared | kPlaybackComplete | kPaused))) {
        p->at_eos = false;
        p->state = kStarted;
        p->file->start();  // its MEDIA_STARTED comes with the first picture and the first sound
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
        if (p->file) p->file->pause();
        if (p->track) p->track->pause();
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
        if (p->file) p->file->pause();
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
    std::shared_ptr<FilePlayer> file;
    {
      std::lock_guard<std::mutex> guard(p->lock);
      if (p->has_player && (p->state & (kStarted | kPrepared | kPaused | kPlaybackComplete))) file = p->file;
      if (file) p->at_eos = false;
    }
    if (file && file->duration_us() < 0) {
      report(rt, *p, kUnknownError);  // "Stream has no duration and is therefore not seekable."
      return 0;
    }
    if (file) {  // MEDIA_SEEK_COMPLETE comes with the picture there
      notify(rt, *p, kMediaPaused, 0, 0);
      file->seek(std::clamp<int64_t>(msec, 0, (file->duration_us() + 500) / 1000) * 1000, a.i32(3), true);
      return 0;
    }
    {
      std::lock_guard<std::mutex> guard(p->lock);
      if (p->has_player && p->track && (p->state & (kStarted | kPrepared | kPaused | kPlaybackComplete))) {
        int64_t duration = duration_ms(*p, *p->track);
        if (duration < 0) {
          status = kUnknownError;  // likewise
        } else {
          msec = std::clamp<int64_t>(msec, 0, duration);
          p->track->seek(uint32_t(msec * int64_t(p->track->params().sample_rate) / 1000));
          p->at_eos = false;
          seeked = true;
        }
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
      } else if (p->file) {
        msec = int32_t((p->file->position_us() + 500) / 1000);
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
      } else if (p->file) {
        msec = int32_t(to_duration_ms(p->file->duration_us()));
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
    if (p->file) p->file->set_looping(p->loop);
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
    if (p->file) p->file->set_volume(p->volume[0], p->volume[1]);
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
    auto p = player(rt, a.h(0));
    std::lock_guard<std::mutex> guard(p->lock);
    return rt::ret_int(p->video_width);
  });
  r.bind(mp, "getVideoHeight", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    std::lock_guard<std::mutex> guard(p->lock);
    return rt::ret_int(p->video_height);
  });
  // MediaPlayer::setParameter (audio attributes...): accepted.
  r.bind(mp, "setParameter", "(ILandroid/os/Parcel;)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    player(rt, a.h(0));
    return rt::ret_bool(true);
  });
  r.bind(mp, "native_invoke", "(Landroid/os/Parcel;Landroid/os/Parcel;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    return rt::ret_int(invoke(rt, *p, a.h(1), a.h(2)));
  }, rt::ApiStatus::kPartial, "ni sous-titres, ni choix d'une autre piste");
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
