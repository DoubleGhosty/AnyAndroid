package aa.host.services;

import aa.host.HostHello;
import android.os.SystemClock;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.List;

/**
 * The screen lock credential of the device: Windows Hello, when the person has set it up. The "trust", "window",
 * "lock_settings", "gatekeeper", "auth" and keystore services all ask here, and so agree.
 *
 * <p>It also keeps what keystore2 knows of the verifications (its authentication tokens, enforcements.rs): nothing of it leaves
 * the system's process, and only {@link AuthService} adds to it, once Windows has said "Verified".
 */
final class DeviceCredential {
  /** HardwareAuthenticatorType.PASSWORD: what a PIN, a pattern or a password is for a key. */
  static final int PASSWORD = 1;
  private static final File USER_ID = new File("/data/misc/gatekeeper/aa-user-id");

  /** An operation of a key that needs a verification of its own. Its challenge names it to BiometricPrompt. */
  static final class Approval {
    final long challenge;
    private final long secureUserId;
    private boolean given;

    private Approval(long challenge, long secureUserId) {
      this.challenge = challenge;
      this.secureUserId = secureUserId;
    }

    boolean isGiven() {
      synchronized (DeviceCredential.class) {
        return given;
      }
    }

    void forget() {
      synchronized (DeviceCredential.class) {
        waiting.remove(this);
      }
    }
  }

  private static final int MOST_WAITING = 64;
  private static final SecureRandom random = new SecureRandom();
  private static final List<Approval> waiting = new ArrayList<>();
  private static long secureUserId;
  /** By SystemClock.elapsedRealtime, and for which secure user id; -1: never since the device started. */
  private static long verifiedAt = -1, verifiedId;

  private DeviceCredential() {}

  /** May wait for Windows, two seconds at most. */
  static boolean isSet() {
    return HostHello.configured();
  }

  /**
   * GateKeeper's secure user id, which keys are bound to: 0 without a credential. Windows does not tell when its own is
   * removed and made again, so the id stays the same then; on a phone the keys would be lost.
   */
  static long secureUserId() {
    if (!isSet()) return 0;
    synchronized (DeviceCredential.class) {
      if (secureUserId == 0) secureUserId = load();
      return secureUserId;
    }
  }

  private static long load() {
    try (DataInputStream in = new DataInputStream(new FileInputStream(USER_ID))) {
      long id = in.readLong();
      if (id != 0) return id;
    } catch (IOException e) {
      // the first time
    }
    long id = nonZero();
    USER_ID.getParentFile().mkdirs();
    try (DataOutputStream out = new DataOutputStream(new FileOutputStream(USER_ID))) {
      out.writeLong(id);
    } catch (IOException e) {
      android.util.Log.w("DeviceCredential", "Cannot keep the secure user id: keys bound to it will not outlive the device", e);
    }
    return id;
  }

  private static long nonZero() {
    long value;
    do value = random.nextLong(); while (value == 0);
    return value;
  }

  /** Windows has just recognized the person. `challenge`: of the operation the application asked for, or 0. */
  static void verified(long challenge) {
    long id = secureUserId();
    if (id == 0) return;
    synchronized (DeviceCredential.class) {
      verifiedAt = SystemClock.elapsedRealtime();
      verifiedId = id;
      if (challenge == 0) return;
      for (Approval a : waiting) if (a.challenge == challenge && a.secureUserId == id) a.given = true;
      waiting.removeIf(a -> a.given);
    }
  }

  /** Of the last verification, or -1. */
  static synchronized long lastVerified(long id) {
    return id != 0 && id == verifiedId ? verifiedAt : -1;
  }

  /** For a key bound to `id`. */
  static synchronized Approval expect(long id) {
    // Those of applications that gave up, or died, would stay.
    if (waiting.size() == MOST_WAITING) waiting.remove(0);
    Approval a = new Approval(nonZero(), id);
    waiting.add(a);
    return a;
  }
}
