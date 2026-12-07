// android.media.MediaPlayer natives (android_media_MediaPlayer.cpp of android-17.0.0_r1), for a
// device without a media server: AnyAndroid plays no audio nor video yet.
//
// What Android does when the client MediaPlayer cannot reach IMediaPlayerService is reproduced:
// the player is created and released normally (native_setup, _reset, _release,
// native_finalize); getCurrentPosition on a player without a source answers INVALID_OPERATION,
// which libmedia turns into an error event while idle (MediaPlayer::notify logs
// "error (-38, 0)", the player goes to the error state, and MediaPlayer.postEventFromNative
// hands MEDIA_ERROR to the application's handler), as the MediaPlayer constructor triggers on
// every phone through its TimeProvider; and every data source is refused with the status libmedia returns then,
// UNKNOWN_ERROR, turned into the exception of process_media_player_call:
// "setDataSource failed.: status=0x80000000" (IOException), "setDataSourceFD failed.…"
// (IOException), "setDataSourceCallback failed.…" (RuntimeException). Callers that expect an
// unplayable source (Ringtone.createLocalMediaPlayer, which then falls back on the remote
// player or none) keep working; the natives are declared kStub so that the trace says what
// was refused. The other natives (prepare, start, seekTo…) are not implemented: without a
// source they are never legitimately reached.
//
// Handle table: 0x1134 (one entry per player, in MediaPlayer.mNativeContext).
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>

#include "framework-bridge/handles.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/media_bridge.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;
using S = rt::ApiStatus;

// libmedia's MediaPlayer, as far as this side keeps it: its listener (the WeakReference given
// to native_setup, as JNIMediaPlayerListener keeps it), its state and its audio session.
struct Player {
  std::mutex lock;
  rt::GlobalRef weak_this;
  bool idle = true;  // MEDIA_PLAYER_IDLE; otherwise MEDIA_PLAYER_STATE_ERROR (no other state without a source)
  int32_t audio_session = 0;
};

// media/mediaplayer.h: MEDIA_ERROR; utils/Errors.h: INVALID_OPERATION.
constexpr int32_t kMediaError = 100;
constexpr int32_t kInvalidOperation = -38;

// process_media_player_call without an exception: MediaPlayer::notify(MEDIA_ERROR, status, 0).
// Without a player of the service, only an idle player reports it; it then enters the error
// state, and the listener posts the event to Java.
void notify_error(Runtime& rt, Player& p, int32_t status) {
  Handle weak = kNull;
  {
    std::lock_guard<std::mutex> l(p.lock);
    if (!p.idle) return;  // "callback on disconnected mediaplayer"
    p.idle = false;
    weak = p.weak_this.get();
  }
  std::string line = "E/MediaPlayerNative: error (" + std::to_string(status) + ", 0)\n";
  std::fwrite(line.data(), 1, line.size(), stderr);
  std::fflush(stderr);
  // JNIMediaPlayerListener::notify: an exception of the handler is logged and cleared.
  try {
    rt.call_static("Landroid/media/MediaPlayer;", "postEventFromNative", "(Ljava/lang/Object;IIILjava/lang/Object;)V",
                   {weak, uint32_t(kMediaError), uint32_t(status), 0u, kNull});
  } catch (const rt::JavaThrow&) {
    std::fputs("W/MediaPlayerNative: An exception occurred while notifying an event.\n", stderr);
  }
}

// Kind tag: unique across the runtime (tests/check_handle_kinds.cmake).
HandleTable<Player>& players() {
  static auto* t = new HandleTable<Player>(0x1134);  // never destroyed
  return *t;
}

// UNKNOWN_ERROR of utils/Errors.h: what MediaPlayer::setDataSource returns without a service.
constexpr uint32_t kUnknownError = 0x80000000u;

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

// setMediaPlayer: stores the new player and returns the old one, released by the caller.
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

// process_media_player_call for a status other than OK, INVALID_OPERATION, BAD_VALUE and
// PERMISSION_DENIED: the message with the status appended.
[[noreturn]] void refuse(Runtime& rt, const char* exception, const char* message) {
  char msg[256];
  std::snprintf(msg, sizeof msg, "%s: status=0x%X", message, kUnknownError);
  rt.throw_new(exception, msg);
}

void release(Runtime& rt, Handle thiz) {
  int64_t old = set_context(rt, thiz, 0);
  if (old != 0) players().remove(old);
}

}  // namespace

void register_framework_media_player(rt::NativeRegistry& r) {
  const char* mp = "Landroid/media/MediaPlayer;";
  // Field and method ids of the class: nothing to look up here.
  r.bind(mp, "native_init", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(mp, "native_setup", "(Ljava/lang/Object;Landroid/os/Parcel;I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = std::make_shared<Player>();
    p->weak_this = rt::GlobalRef(rt, a.h(1));
    p->audio_session = a.i32(3);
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
  // MediaPlayer::reset_l without a player of the service: back to idle, NO_ERROR.
  r.bind(mp, "_reset", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    std::lock_guard<std::mutex> l(p->lock);
    p->idle = true;
    return 0;
  });
  // The session given to native_setup; AUDIO_SESSION_ALLOCATE (0) stays 0, which is what
  // AudioSystem::newAudioUniqueId answers without an audio flinger (AUDIO_UNIQUE_ID_ALLOCATE).
  r.bind(mp, "getAudioSessionId", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    std::lock_guard<std::mutex> l(p->lock);
    return rt::ret_int(p->audio_session);
  });
  // MediaPlayer::getCurrentPosition without a player of the service: INVALID_OPERATION, msec
  // left unset (0 here).
  r.bind(mp, "getCurrentPosition", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto p = player(rt, a.h(0));
    notify_error(rt, *p, kInvalidOperation);
    return rt::ret_int(0);
  });
  r.bind(
      mp, "nativeSetDataSource", "(Landroid/os/IBinder;Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;)V",
      [](Runtime& rt, NativeArgs& a) -> uint64_t {
        player(rt, a.h(0));
        if (a.h(2) == kNull) rt.throw_new("Ljava/lang/IllegalArgumentException;");
        refuse(rt, "Ljava/io/IOException;", "setDataSource failed.");
      },
      S::kStub, "pas de serveur multimédia : la source est refusée (IOException, status=0x80000000)");
  r.bind(
      mp, "_setDataSource", "(Ljava/io/FileDescriptor;JJ)V",
      [](Runtime& rt, NativeArgs& a) -> uint64_t {
        player(rt, a.h(0));
        if (a.h(1) == kNull) rt.throw_new("Ljava/lang/IllegalArgumentException;");
        refuse(rt, "Ljava/io/IOException;", "setDataSourceFD failed.");
      },
      S::kStub, "pas de serveur multimédia : la source est refusée (IOException, status=0x80000000)");
  r.bind(
      mp, "_setDataSource", "(Landroid/media/MediaDataSource;)V",
      [](Runtime& rt, NativeArgs& a) -> uint64_t {
        player(rt, a.h(0));
        if (a.h(1) == kNull) rt.throw_new("Ljava/lang/IllegalArgumentException;");
        refuse(rt, "Ljava/lang/RuntimeException;", "setDataSourceCallback failed.");
      },
      S::kStub, "pas de serveur multimédia : la source est refusée (RuntimeException, status=0x80000000)");
}

}  // namespace aa::bridge
