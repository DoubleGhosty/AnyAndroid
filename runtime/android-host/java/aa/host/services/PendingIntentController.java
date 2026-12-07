package aa.host.services;

import android.app.ActivityManager;
import android.app.PendingIntent;
import android.app.compat.CompatChanges;
import android.content.IIntentSender;
import android.content.Intent;
import android.os.Bundle;
import android.os.IBinder;
import java.lang.ref.WeakReference;
import java.util.HashMap;
import java.util.Objects;

/**
 * The intent senders behind PendingIntent: com.android.server.am.PendingIntentController and the
 * Key of PendingIntentRecord of android-17.0.0_r1, with the checks that
 * ActivityManagerService.getIntentSenderWithFeatureAsApp makes before them.
 *
 * <p>What is reproduced: the key (type, package, feature, activity token, who, request code, last
 * intent compared with Intent.filterEquals, its resolved type, flags without NO_CREATE,
 * CANCEL_CURRENT and UPDATE_CURRENT, user) and its hash; one record per key, kept through a weak
 * reference as the system does; FLAG_NO_CREATE, FLAG_CANCEL_CURRENT (the old record is canceled,
 * which also removes its alarms) and FLAG_UPDATE_CURRENT (the extras of the new intent replace
 * those of the kept one); the copies of the intents; the refusals of AMS (empty array, file
 * descriptors, FLAG_RECEIVER_BOOT_UPGRADE on a broadcast, a mutable implicit intent from an
 * application targeting Android 14 or later, a package that is not the caller's, another user);
 * cancelIntentSender and getInfoForIntentSender.
 *
 * <p>Not done yet: <b>sending</b> (IIntentSender.send, sendIntentSender): starting a service,
 * an activity or a broadcast from a pending intent is not implemented, and the trace of the
 * services shows it when an application tries. INTENT_SENDER_ACTIVITY_RESULT (kept by the
 * activity task manager for startActivityForResult) is refused explicitly. Cancel listeners,
 * ActivityOptions of the creator and per-uid statistics are not kept.
 */
final class PendingIntentController {
  /** ActivityManager.INTENT_SENDER_UNKNOWN, BROADCAST, ACTIVITY_RESULT. */
  private static final int INTENT_SENDER_UNKNOWN = 0;
  private static final int INTENT_SENDER_BROADCAST = 1;
  private static final int INTENT_SENDER_ACTIVITY_RESULT = 3;
  /** PendingIntent.FLAG_NO_CREATE, FLAG_CANCEL_CURRENT, FLAG_UPDATE_CURRENT, FLAG_IMMUTABLE. */
  private static final int FLAG_NO_CREATE = 1 << 29;
  private static final int FLAG_CANCEL_CURRENT = 1 << 28;
  private static final int FLAG_UPDATE_CURRENT = 1 << 27;
  private static final int FLAG_IMMUTABLE = 1 << 26;
  /** PendingIntent.BLOCK_MUTABLE_IMPLICIT_PENDING_INTENT. */
  private static final long BLOCK_MUTABLE_IMPLICIT_PENDING_INTENT = 236704164L;
  /** Intent.FLAG_RECEIVER_BOOT_UPGRADE, Intent.EXTENDED_FLAG_FILTER_MISMATCH. */
  private static final int FLAG_RECEIVER_BOOT_UPGRADE = 0x02000000;
  private static final int EXTENDED_FLAG_FILTER_MISMATCH = 1;
  /** UserHandle.USER_CURRENT, USER_CURRENT_OR_SELF; Process.INVALID_UID and SYSTEM_UID. */
  private static final int USER_CURRENT = -2;
  private static final int USER_CURRENT_OR_SELF = -3;
  private static final int INVALID_UID = -1;
  private static final int SYSTEM_UID = 1000;
  /** The only user of AnyAndroid. */
  private static final int USER_OWNER = 0;

  /** PendingIntentRecord.Key. */
  static final class Key {
    private static final int ODD_PRIME_NUMBER = 37;

    final int type;
    final String packageName;
    final String featureId;
    final IBinder activity;
    final String who;
    final int requestCode;
    final Intent requestIntent;
    final String requestResolvedType;
    Intent[] allIntents;
    String[] allResolvedTypes;
    final int flags;
    final int hashCode;
    final int userId;

    Key(int t, String p, String featureId, IBinder a, String w, int r, Intent[] i, String[] it, int f, int userId) {
      type = t;
      packageName = p;
      this.featureId = featureId;
      activity = a;
      who = w;
      requestCode = r;
      requestIntent = i != null ? i[i.length - 1] : null;
      requestResolvedType = it != null ? it[it.length - 1] : null;
      allIntents = i;
      allResolvedTypes = it;
      flags = f;
      this.userId = userId;

      int hash = 23;
      hash = (ODD_PRIME_NUMBER * hash) + f;
      hash = (ODD_PRIME_NUMBER * hash) + r;
      hash = (ODD_PRIME_NUMBER * hash) + userId;
      if (w != null) hash = (ODD_PRIME_NUMBER * hash) + w.hashCode();
      if (a != null) hash = (ODD_PRIME_NUMBER * hash) + a.hashCode();
      if (requestIntent != null) hash = (ODD_PRIME_NUMBER * hash) + requestIntent.filterHashCode();
      if (requestResolvedType != null) hash = (ODD_PRIME_NUMBER * hash) + requestResolvedType.hashCode();
      hash = (ODD_PRIME_NUMBER * hash) + (p != null ? p.hashCode() : 0);
      hash = (ODD_PRIME_NUMBER * hash) + t;
      hashCode = hash;
    }

    @Override
    public boolean equals(Object otherObj) {
      if (!(otherObj instanceof Key)) return false;
      Key other = (Key) otherObj;
      if (type != other.type || userId != other.userId) return false;
      if (!Objects.equals(packageName, other.packageName) || !Objects.equals(featureId, other.featureId)) return false;
      if (activity != other.activity || !Objects.equals(who, other.who) || requestCode != other.requestCode) {
        return false;
      }
      if (requestIntent != other.requestIntent) {
        if (requestIntent != null) {
          if (!requestIntent.filterEquals(other.requestIntent)) return false;
        } else if (other.requestIntent != null) {
          return false;
        }
      }
      return Objects.equals(requestResolvedType, other.requestResolvedType) && flags == other.flags;
    }

    @Override
    public int hashCode() {
      return hashCode;
    }
  }

  /** PendingIntentRecord: what the application holds inside its PendingIntent. */
  static final class Record extends IIntentSender.Stub {
    final Key key;
    final int uid;
    final WeakReference<Record> ref;
    boolean canceled;

    Record(Key key, int uid) {
      this.key = key;
      this.uid = uid;
      this.ref = new WeakReference<>(this);
    }
  }

  private final PackageService packages;
  private final AlarmService alarms;
  private final HashMap<Key, WeakReference<Record>> records = new HashMap<>();

  PendingIntentController(PackageService packages, AlarmService alarms) {
    this.packages = packages;
    this.alarms = alarms;
  }

  /** ActivityManagerService.getIntentSenderWithFeatureAsApp, then PendingIntentController.getIntentSender. */
  IIntentSender getIntentSenderAsApp(int type, String packageName, String featureId, IBinder token,
      String resultWho, int requestCode, Intent[] intents, String[] resolvedTypes, int flags, Bundle bOptions,
      int userId, int owningUid) {
    if (intents != null) {
      if (intents.length < 1) throw new IllegalArgumentException("Intents array length must be >= 1");
      for (int i = 0; i < intents.length; i++) {
        Intent intent = intents[i];
        if (intent == null) continue;
        if (intent.hasFileDescriptors()) throw new IllegalArgumentException("File descriptors passed in Intent");
        if (type == INTENT_SENDER_BROADCAST && (intent.getFlags() & FLAG_RECEIVER_BOOT_UPGRADE) != 0) {
          throw new IllegalArgumentException("Can't use FLAG_RECEIVER_BOOT_UPGRADE here");
        }
        boolean isActivityResultType = type == INTENT_SENDER_ACTIVITY_RESULT;
        if (PendingIntent.isNewMutableDisallowedImplicitPendingIntent(flags, intent, isActivityResultType)
            && CompatChanges.isChangeEnabled(BLOCK_MUTABLE_IMPLICIT_PENDING_INTENT)) {
          throw new IllegalArgumentException(packageName + ": Targeting U+ (version 34 and above) disallows"
              + " creating or retrieving a PendingIntent with FLAG_MUTABLE, an implicit Intent within and"
              + " without FLAG_NO_CREATE and FLAG_ALLOW_UNSAFE_IMPLICIT_INTENT for security reasons. To"
              + " retrieve an already existing PendingIntent, use FLAG_NO_CREATE, however, to create a new"
              + " PendingIntent with an implicit Intent use FLAG_IMMUTABLE.");
        }
        intents[i] = new Intent(intent);
        intents[i].removeExtendedFlags(EXTENDED_FLAG_FILTER_MISMATCH);
      }
      if (resolvedTypes != null && resolvedTypes.length != intents.length) {
        throw new IllegalArgumentException("Intent array length does not match resolvedTypes length");
      }
    }
    if (bOptions != null && bOptions.hasFileDescriptors()) {
      throw new IllegalArgumentException("File descriptors passed in options");
    }

    // UserController.handleIncomingUser: a single user, 0; USER_CURRENT is kept for the send.
    int user = userId;
    if (userId != USER_CURRENT) {
      if (userId == USER_CURRENT_OR_SELF) user = USER_OWNER;
      if (user != USER_OWNER) {
        throw new SecurityException("Permission Denial: getIntentSender asks to run as user " + userId
            + " but is calling from uid " + owningUid + "; this requires android.permission.INTERACT_ACROSS_USERS_FULL"
            + " or android.permission.INTERACT_ACROSS_USERS");
      }
    }

    if (owningUid != 0 && owningUid != SYSTEM_UID && packages.getPackageUid(packageName, 0, USER_OWNER) != owningUid) {
      throw new SecurityException("Permission Denial: getIntentSender() from pid=" + android.os.Process.myPid()
          + ", uid=" + owningUid + " is not allowed to send as package " + packageName);
    }
    if (type == INTENT_SENDER_ACTIVITY_RESULT) {
      throw new UnsupportedOperationException(
          "[AnyAndroid] PendingIntent de résultat d'activité (INTENT_SENDER_ACTIVITY_RESULT) non implémenté");
    }
    return getIntentSender(type, packageName, featureId, owningUid, user, token, resultWho, requestCode, intents,
        resolvedTypes, flags, bOptions);
  }

  private Record getIntentSender(int type, String packageName, String featureId, int callingUid, int userId,
      IBinder token, String resultWho, int requestCode, Intent[] intents, String[] resolvedTypes, int flags,
      Bundle bOptions) {
    synchronized (records) {
      if (intents != null) {
        for (Intent intent : intents) intent.setDefusable(true);
      }
      Bundle.setDefusable(bOptions, true);

      final boolean noCreate = (flags & FLAG_NO_CREATE) != 0;
      final boolean cancelCurrent = (flags & FLAG_CANCEL_CURRENT) != 0;
      final boolean updateCurrent = (flags & FLAG_UPDATE_CURRENT) != 0;
      flags &= ~(FLAG_NO_CREATE | FLAG_CANCEL_CURRENT | FLAG_UPDATE_CURRENT);

      Key key = new Key(type, packageName, featureId, token, resultWho, requestCode, intents, resolvedTypes, flags,
          userId);
      WeakReference<Record> ref = records.get(key);
      Record rec = ref != null ? ref.get() : null;
      if (rec != null) {
        if (!cancelCurrent) {
          if (updateCurrent) {
            if (rec.key.requestIntent != null) {
              rec.key.requestIntent.replaceExtras(intents != null ? intents[intents.length - 1] : null);
            }
            if (intents != null) {
              intents[intents.length - 1] = rec.key.requestIntent;
              rec.key.allIntents = intents;
              rec.key.allResolvedTypes = resolvedTypes;
            } else {
              rec.key.allIntents = null;
              rec.key.allResolvedTypes = null;
            }
          }
          return rec;
        }
        makeIntentSenderCanceled(rec);
        records.remove(key);
      }
      if (noCreate) return rec;
      rec = new Record(key, callingUid);
      records.put(key, rec.ref);
      return rec;
    }
  }

  /** PendingIntentController.cancelIntentSender(IIntentSender). */
  void cancelIntentSender(IIntentSender sender, int callingUid) {
    if (!(sender instanceof Record)) return;
    synchronized (records) {
      Record rec = (Record) sender;
      if (callingUid != 0 && callingUid != SYSTEM_UID
          && packages.getPackageUid(rec.key.packageName, 0, USER_OWNER) != callingUid) {
        throw new SecurityException("Permission Denial: cancelIntentSender() from pid=" + android.os.Process.myPid()
            + ", uid=" + callingUid + " is not allowed to cancel package " + rec.key.packageName);
      }
      makeIntentSenderCanceled(rec);
      records.remove(rec.key);
    }
  }

  /** ActivityManagerService.getInfoForIntentSender: one package, never filtered from itself. */
  ActivityManager.PendingIntentInfo getInfoForIntentSender(IIntentSender sender) {
    if (sender instanceof Record) {
      Record res = (Record) sender;
      return new ActivityManager.PendingIntentInfo(res.key.packageName, res.uid,
          (res.key.flags & FLAG_IMMUTABLE) != 0, res.key.type);
    }
    return new ActivityManager.PendingIntentInfo(null, INVALID_UID, false, INTENT_SENDER_UNKNOWN);
  }

  /** makeIntentSenderCanceled: canceled, and its alarms are removed (AlarmManagerInternal.remove). */
  private void makeIntentSenderCanceled(Record rec) {
    rec.canceled = true;
    alarms.removeForCanceledIntentSender(new PendingIntent(rec));
  }
}
