package aa.host.services;

import aa.host.Reflect;
import android.media.AudioFormat;
import android.media.AudioRecordingConfiguration;
import android.media.IRecordingConfigDispatcher;
import android.media.audiofx.AudioEffect;
import android.os.IBinder;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * Who records (RecordingActivityMonitor of AudioService, android-17.0.0_r1): AudioManager lists the active recordings and
 * tells of their changes. A recorder says when it starts and stops, the audio policy with what and whether it hears silence.
 */
final class RecordingMonitor {
  /** AudioManager.RECORD_RIID_INVALID. */
  private static final int INVALID = -1;
  /** AudioManager.RECORDER_STATE_STARTED, RECORDER_STATE_STOPPED. */
  private static final int STARTED = 0, STOPPED = 1;

  /** RecordingState. */
  private static final class State {
    final IBinder recorder;
    IBinder.DeathRecipient death;
    boolean active;
    AudioRecordingConfiguration config;

    State(IBinder recorder) {
      this.recorder = recorder;
    }

    boolean records() {
      return active && config != null;
    }
  }

  private static final class Client {
    final IRecordingConfigDispatcher callback;
    final boolean privileged;

    Client(IRecordingConfigDispatcher callback, boolean privileged) {
      this.callback = callback;
      this.privileged = privileged;
    }
  }

  private final PackageService packages;
  /** Told when the list changes, before the clients: the audio mode depends on it. */
  private final Runnable changed;
  private final Map<Integer, State> states = new java.util.LinkedHashMap<>();
  private final Map<IBinder, Client> clients = new HashMap<>();

  RecordingMonitor(PackageService packages, Runnable changed) {
    this.packages = packages;
    this.changed = changed;
  }

  int track(IBinder recorder) {
    if (recorder == null) return INVALID;
    int riid = (Integer) Reflect.callStatic(Reflect.type("android.media.AudioSystem"), "newAudioRecorderId");
    State s = new State(recorder);
    s.death = () -> release(riid);
    try {
      recorder.linkToDeath(s.death, 0);
    } catch (Exception e) {  // its process is already dead
      return INVALID;
    }
    synchronized (states) {
      states.put(riid, s);
    }
    return riid;
  }

  void event(int riid, int event) {
    if (event != STARTED && event != STOPPED) return;
    boolean tell;
    synchronized (states) {
      State s = states.get(riid);
      if (s == null) return;
      boolean active = event == STARTED;
      tell = s.active != active && s.config != null;
      s.active = active;
    }
    if (tell) dispatch();
  }

  void release(int riid) {
    State s;
    synchronized (states) {
      s = states.remove(riid);
    }
    if (s == null) return;
    s.recorder.unlinkToDeath(s.death, 0);
    if (s.records()) dispatch();
  }

  /** What a recorder records with: the policy's RECORD_CONFIG_EVENT_UPDATE. */
  void update(int riid, int uid, int session, int source, AudioFormat client, AudioFormat device, int patch, int port,
      boolean silenced, int deviceSource) {
    String[] names = packages.getPackagesForUid(uid);
    AudioEffect.Descriptor[] none = new AudioEffect.Descriptor[0];
    AudioRecordingConfiguration config = new AudioRecordingConfiguration(uid, session, source, client, device, patch,
        names == null || names.length == 0 ? "" : names[0], port, silenced, deviceSource, none, none);
    boolean tell;
    synchronized (states) {
      State s = states.get(riid);
      if (s == null || config.equals(s.config)) return;
      s.config = config;
      tell = s.active;
    }
    if (tell) dispatch();
  }

  /** isRecordingActiveForUid, or for one source of it (0: any). */
  boolean records(int uid, int source) {
    synchronized (states) {
      for (State s : states.values()) {
        if (s.records() && s.config.getClientUid() == uid && !s.config.isClientSilenced()
            && (source == 0 || s.config.getClientAudioSource() == source)) {
          return true;
        }
      }
    }
    return false;
  }

  /** The active recordings; without their owner's name for who may not know it. */
  List<AudioRecordingConfiguration> active(boolean privileged) {
    List<AudioRecordingConfiguration> out = new ArrayList<>();
    synchronized (states) {
      for (State s : states.values()) {
        if (s.records()) out.add(privileged ? s.config : AudioRecordingConfiguration.anonymizedCopy(s.config));
      }
    }
    return out;
  }

  private void dispatch() {
    changed.run();
    List<Client> told;
    synchronized (clients) {
      told = new ArrayList<>(clients.values());
    }
    for (Client c : told) {
      try {
        c.callback.dispatchRecordingConfigChange(active(c.privileged));
      } catch (Exception e) {  // its process died: its death takes it out
      }
    }
  }

  void register(IRecordingConfigDispatcher callback, boolean privileged) {
    if (callback == null) return;
    IBinder binder = callback.asBinder();
    synchronized (clients) {
      clients.put(binder, new Client(callback, privileged));
    }
    try {
      binder.linkToDeath(() -> {
        synchronized (clients) {
          clients.remove(binder);
        }
      }, 0);
    } catch (Exception e) {  // its process is already dead
      unregister(callback);
    }
  }

  void unregister(IRecordingConfigDispatcher callback) {
    if (callback == null) return;
    synchronized (clients) {
      clients.remove(callback.asBinder());
    }
  }
}
