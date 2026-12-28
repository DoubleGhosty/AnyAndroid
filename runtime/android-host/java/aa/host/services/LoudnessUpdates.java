package aa.host.services;

import aa.host.Reflect;
import android.media.AudioPlaybackConfiguration;
import android.media.ILoudnessCodecUpdatesDispatcher;
import android.media.LoudnessCodecInfo;
import android.os.Binder;
import android.os.PersistableBundle;
import android.os.RemoteCallbackList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

/**
 * LoudnessCodecHelper: the loudness parameters a decoder should use on the device its sound goes to
 * (LoudnessCodecController). An application starts the updates of an audio session, adds its decoders, and is told of
 * their parameters. Android answers without any measure of the device: the built-in speaker of a phone is of the small
 * range of CTA-2075 unless audio.loudness.builtin-speaker-spl-range-size says otherwise. Every sound goes to that
 * speaker here, so a player is told once, when it starts.
 */
final class LoudnessUpdates {
  /** LoudnessCodecInfo.CodecMetadataType. */
  private static final int METADATA_MPEG_4 = 1, METADATA_MPEG_D = 2;

  /** LoudnessTrackId: an audio session of a process. */
  private static final class Track {
    final int session;
    final int pid;

    Track(int session, int pid) {
      this.session = session;
      this.pid = pid;
    }

    @Override
    public boolean equals(Object o) {
      return o instanceof Track && ((Track) o).session == session && ((Track) o).pid == pid;
    }

    @Override
    public int hashCode() {
      return 31 * session + pid;
    }

    @Override
    public String toString() {
      return "Loudness track id: session ID: " + session + " pid: " + pid;
    }
  }

  /** mStartedConfigInfo and mStartedConfigPiids: what was started, its decoders, its players. */
  private static final class Started {
    final Set<LoudnessCodecInfo> codecs = new HashSet<>();
    final Set<Integer> players = new HashSet<>();
  }

  private final Map<Track, Started> started = new HashMap<>();
  /** mPiidToDeviceIdCache: the players whose device is known. */
  private final Set<Integer> routed = new HashSet<>();

  private final RemoteCallbackList<ILoudnessCodecUpdatesDispatcher> dispatchers =
      new RemoteCallbackList<ILoudnessCodecUpdatesDispatcher>() {
        @Override
        public void onCallbackDied(ILoudnessCodecUpdatesDispatcher callback, Object cookie) {
          synchronized (started) {
            started.keySet().removeIf(t -> t.pid == (Integer) cookie);
          }
          super.onCallbackDied(callback, cookie);
        }
      };

  void register(ILoudnessCodecUpdatesDispatcher dispatcher) {
    dispatchers.register(dispatcher, Binder.getCallingPid());
  }

  void unregister(ILoudnessCodecUpdatesDispatcher dispatcher) {
    dispatchers.unregister(dispatcher);
  }

  /** `active`: the active players, of every process. */
  void start(int session, List<AudioPlaybackConfiguration> active) {
    Track track = new Track(session, Binder.getCallingPid());
    synchronized (started) {
      if (started.containsKey(track)) {
        warn("Already started loudness updates for config: " + track);
        return;
      }
      Started s = new Started();
      for (AudioPlaybackConfiguration p : active) {
        if (of(p).equals(track)) s.players.add(p.getPlayerInterfaceId());
      }
      started.put(track, s);
    }
  }

  void stop(int session) {
    Track track = new Track(session, Binder.getCallingPid());
    synchronized (started) {
      Started s = started.remove(track);
      if (s == null) {
        warn("Loudness updates are already stopped config: " + track);
        return;
      }
      routed.removeAll(s.players);
    }
  }

  /** The parameters of the new decoder alone, under the hash of its MediaCodec. */
  void add(int session, int codecHash, LoudnessCodecInfo info, List<AudioPlaybackConfiguration> active) {
    Track track = new Track(session, Binder.getCallingPid());
    synchronized (started) {
      Started s = started.get(track);
      if (s == null) {
        warn("Cannot add new loudness info for stopped config " + track);
        return;
      }
      s.codecs.add(info);
      for (AudioPlaybackConfiguration p : active) {
        if (!of(p).equals(track)) continue;
        s.players.add(p.getPlayerInterfaceId());
        break;
      }
    }
    PersistableBundle update = new PersistableBundle();
    update.putPersistableBundle(Integer.toString(codecHash), parameters(info));
    dispatch(session, update);
  }

  void remove(int session, LoudnessCodecInfo info) {
    Track track = new Track(session, Binder.getCallingPid());
    synchronized (started) {
      Started s = started.get(track);
      if (s == null) {
        warn("Cannot remove loudness info for stopped config " + track);
      } else if (!s.codecs.remove(info)) {
        warn("Could not find to remove codecInfo " + info);
      }
    }
  }

  /** updateCodecParameters: a player that has just got its device is told of all the decoders of its session. */
  void playbackChanged(List<AudioPlaybackConfiguration> players) {
    Map<Track, PersistableBundle> updates = new HashMap<>();
    synchronized (started) {
      Set<Integer> known = new HashSet<>();
      for (AudioPlaybackConfiguration p : players) known.add(p.getPlayerInterfaceId());
      routed.retainAll(known);
      for (AudioPlaybackConfiguration p : players) {
        if (!p.isActive() || !routed.add(p.getPlayerInterfaceId())) continue;
        Started s = started.get(of(p));
        if (s == null) continue;
        s.players.add(p.getPlayerInterfaceId());
        if (s.codecs.isEmpty()) continue;
        PersistableBundle all = new PersistableBundle();
        for (LoudnessCodecInfo info : s.codecs) all.putPersistableBundle(Integer.toString(info.hashCode()), parameters(info));
        updates.put(of(p), all);
      }
    }
    for (Map.Entry<Track, PersistableBundle> u : updates.entrySet()) dispatch(u.getKey().session, u.getValue());
  }

  private static Track of(AudioPlaybackConfiguration player) {
    return new Track(player.getSessionId(), player.getClientPid());
  }

  /** dispatchNewLoudnessParameters: to every client; each keeps what is of its own sessions. */
  private void dispatch(int session, PersistableBundle update) {
    synchronized (dispatchers) {
      int count = dispatchers.beginBroadcast();
      for (int i = 0; i < count; i++) {
        try {
          dispatchers.getBroadcastItem(i).dispatchLoudnessCodecParameterChange(session, update);
        } catch (Exception e) {  // its process died
          System.err.println("E/AudioService: Error dispatching for sessionId " + session + ": " + e);
        }
      }
      dispatchers.finishBroadcast();
    }
  }

  /** getDeviceSplRange(DEVICE_OUT_SPEAKER), then createLoudnessParameters. */
  PersistableBundle parameters(LoudnessCodecInfo info) {
    String range = (String) Reflect.callStatic(Reflect.type("android.os.SystemProperties"), "get",
        "audio.loudness.builtin-speaker-spl-range-size", "unknown");
    // Default for a phone; a value that is not one of the three is SPL_RANGE_UNKNOWN, as the medium one.
    if (range.equals("unknown")) range = "small";
    int level;
    int heavy;
    int effect;
    switch (range) {
      case "large":  // -31 dB
        level = 124;
        heavy = 0;
        effect = 6;
        break;
      case "small":  // -16 dB, limited playback range compression
        level = 64;
        heavy = 1;
        effect = 3;
        break;
      default:  // -24 dB, general compression
        level = 96;
        heavy = info.isDownmixing ? 1 : 0;
        effect = 6;
        break;
    }
    // MediaFormat.KEY_AAC_DRC_TARGET_REFERENCE_LEVEL, KEY_AAC_DRC_HEAVY_COMPRESSION, KEY_AAC_DRC_EFFECT_TYPE.
    PersistableBundle out = new PersistableBundle();
    out.putInt("aac-target-ref-level", level);
    if (info.metadataType == METADATA_MPEG_4) out.putInt("aac-drc-heavy-compression", heavy);
    if (info.metadataType == METADATA_MPEG_D) out.putInt("aac-drc-effect-type", effect);
    return out;
  }

  private static void warn(String message) {
    System.err.println("W/AudioService: " + message);
  }
}
