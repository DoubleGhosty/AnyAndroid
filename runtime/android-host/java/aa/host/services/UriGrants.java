package aa.host.services;

import android.content.ClipData;
import android.content.ContentProvider;
import android.content.Intent;
import android.content.pm.PathPermission;
import android.content.pm.ProviderInfo;
import android.net.Uri;
import android.os.PatternMatcher;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Iterator;
import java.util.List;
import java.util.LinkedHashSet;
import java.util.Map;
import java.util.Set;

/**
 * The URI permissions (UriGrantsManagerService, UriPermission, UriPermissionOwner and GrantUri of
 * android-17.0.0_r1): what Context.checkUriPermission answers, what grantUriPermission and the
 * FLAG_GRANT_*_URI_PERMISSION flags of an intent give to the package that receives it.
 *
 * <p>A permission is kept by target uid and URI. It is global (grantUriPermission: until it is
 * revoked) or owned: by the activity or the service start the intent was for, and it goes with
 * its last owner. A prefix permission covers the paths under its URI.
 *
 * <p>Checking a grant ({@link #checkGrantFromIntent}) may ask a provider that decides itself
 * (android:forceUriPermissions: MediaProvider), whose process may have to be started: it is done
 * before any lock of the callers is taken, as ActivityStarter does; {@link #grant} then only
 * records.
 *
 * <p>One given with FLAG_GRANT_PERSISTABLE_URI_PERMISSION may be kept by its target
 * (takePersistableUriPermission, {@link UriGrantsService}): it then outlives its owners and the
 * device's restarts ({@link UriGrantsFile}).
 *
 * <p>Not here: other users, the package visibility filter.
 */
final class UriGrants {
  private static final int READ = 0x1;  // Intent.FLAG_GRANT_READ_URI_PERMISSION
  private static final int WRITE = 0x2;  // Intent.FLAG_GRANT_WRITE_URI_PERMISSION
  private static final int PERSISTABLE = 0x40;  // Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION
  private static final int PREFIX = 0x80;  // Intent.FLAG_GRANT_PREFIX_URI_PERMISSION
  /** What grantUriPermission accepts (ActivityManagerService). */
  static final int ALL_FLAGS = READ | WRITE | PERSISTABLE | PREFIX;

  /** UriPermission.STRENGTH_*. */
  private static final int STRENGTH_NONE = 0, STRENGTH_OWNED = 1, STRENGTH_GLOBAL = 2, STRENGTH_PERSISTABLE = 3;

  private static final int MAX_PERSISTED_URI_GRANTS = 512;
  /** UriPermission.INVALID_TIME. */
  static final long INVALID_TIME = Long.MIN_VALUE;

  private static final int ROOT_UID = 0, SYSTEM_UID = 1000;
  /** ActivityManagerService.STOCK_PM_FLAGS | PackageManager.GET_URI_PERMISSION_PATTERNS. */
  private static final long PROVIDER_FLAGS = 0x400 | 0x800;

  /** Asks a provider that wants to decide itself (checkContentProviderUriPermission). */
  interface ProviderCheck {
    boolean allows(Uri uri, int uid, int modeFlags);
  }

  private final PackageService packages;
  private final ProviderCheck providerCheck;
  /** mGrantedUriPermissions: by target uid, then by URI. Its monitor is mLock. */
  private final Map<Integer, Map<GrantUri, Permission>> granted = new HashMap<>();
  private final UriGrantsFile file = new UriGrantsFile();
  /** Those of the file whose provider or target is not on the device this time: they stay in it. */
  private final List<UriGrantsFile.Entry> absent = new ArrayList<>();
  private boolean loaded;

  UriGrants(PackageService packages, ProviderCheck providerCheck) {
    this.packages = packages;
    this.providerCheck = providerCheck;
    packages.changes.onRemoval(r -> removeForPackage(r.packageName, false));
  }

  /** GrantUri: a URI without its user, that user, and whether the paths under it are covered. */
  static final class GrantUri {
    final int sourceUserId;
    final Uri uri;
    final boolean prefix;

    GrantUri(int sourceUserId, Uri uri, int modeFlags) {
      this.sourceUserId = sourceUserId;
      this.uri = uri;
      this.prefix = (modeFlags & PREFIX) != 0;
    }

    /** GrantUri.resolve: the user a content URI names, else the default one. */
    static GrantUri resolve(int defaultUserId, Uri uri, int modeFlags) {
      if (!"content".equals(uri.getScheme())) return new GrantUri(defaultUserId, uri, modeFlags);
      return new GrantUri(ContentProvider.getUserIdFromUri(uri, defaultUserId), ContentProvider.getUriWithoutUserId(uri),
          modeFlags);
    }

    @Override
    public int hashCode() {
      return 31 * (31 * sourceUserId + uri.hashCode()) + (prefix ? 1231 : 1237);
    }

    @Override
    public boolean equals(Object o) {
      if (!(o instanceof GrantUri)) return false;
      GrantUri other = (GrantUri) o;
      return uri.equals(other.uri) && sourceUserId == other.sourceUserId && prefix == other.prefix;
    }

    @Override
    public String toString() {
      return uri + " [user " + sourceUserId + "]" + (prefix ? " [prefix]" : "");
    }

    String toSafeString() {
      return uri.toSafeString() + " [user " + sourceUserId + "]" + (prefix ? " [prefix]" : "");
    }
  }

  /** NeededUriGrants: what an intent gives its target, once checked. */
  static final class Needed {
    final String targetPkg;
    final int targetUid;
    final int flags;
    final Set<GrantUri> uris = new LinkedHashSet<>();

    Needed(String targetPkg, int targetUid, int flags) {
      this.targetPkg = targetPkg;
      this.targetUid = targetUid;
      this.flags = flags;
    }
  }

  /** UriPermissionOwner: an activity or a service start that holds permissions while it lives. */
  final class Owner {
    private final Set<Permission> read = new HashSet<>();
    private final Set<Permission> write = new HashSet<>();

    /** removeUriPermissions: the activity or the start is over. */
    void removeUriPermissions() {
      synchronized (granted) {
        for (Permission p : read) {
          p.readOwners.remove(this);
          forgetIfUnused(p);
        }
        for (Permission p : write) {
          p.writeOwners.remove(this);
          forgetIfUnused(p);
        }
        read.clear();
        write.clear();
      }
    }

    /** removeUriPermission: what the owner gives of this URI. */
    void removeUriPermission(Uri uri, int modeFlags) {
      GrantUri grantUri = GrantUri.resolve(0, uri, modeFlags);
      synchronized (granted) {
        if ((modeFlags & READ) != 0) read.removeIf(p -> p.uri.equals(grantUri) && forget(p, p.readOwners));
        if ((modeFlags & WRITE) != 0) write.removeIf(p -> p.uri.equals(grantUri) && forget(p, p.writeOwners));
      }
    }

    private boolean forget(Permission p, Set<Owner> owners) {
      owners.remove(this);
      forgetIfUnused(p);
      return true;
    }
  }

  /** UriPermission: what a package may do with a URI, and by whom it holds it. */
  static final class Permission {
    final String sourcePkg;
    final String targetPkg;
    final int targetUid;
    final GrantUri uri;
    int globalModeFlags;
    int persistableModeFlags;
    int persistedModeFlags;
    long persistedCreateTime = INVALID_TIME;
    final Set<Owner> readOwners = new HashSet<>();
    final Set<Owner> writeOwners = new HashSet<>();

    Permission(String sourcePkg, String targetPkg, int targetUid, GrantUri uri) {
      this.sourcePkg = sourcePkg;
      this.targetPkg = targetPkg;
      this.targetUid = targetUid;
      this.uri = uri;
    }

    int ownedModeFlags() {
      return (readOwners.isEmpty() ? 0 : READ) | (writeOwners.isEmpty() ? 0 : WRITE);
    }

    int getStrength(int modeFlags) {
      int mode = modeFlags & (READ | WRITE);
      if ((persistableModeFlags & mode) == mode) return STRENGTH_PERSISTABLE;
      if ((globalModeFlags & mode) == mode) return STRENGTH_GLOBAL;
      if ((ownedModeFlags() & mode) == mode) return STRENGTH_OWNED;
      return STRENGTH_NONE;
    }

    void grantModes(int modeFlags, Owner owner) {
      int mode = modeFlags & (READ | WRITE);
      if ((modeFlags & PERSISTABLE) != 0) persistableModeFlags |= mode;
      if (owner == null) {
        globalModeFlags |= mode;
        return;
      }
      if ((mode & READ) != 0 && readOwners.add(owner)) owner.read.add(this);
      if ((mode & WRITE) != 0 && writeOwners.add(owner)) owner.write.add(this);
    }

    /** takePersistableModes: whether what is persisted changed. */
    boolean takePersistable(int modeFlags) {
      int mode = modeFlags & (READ | WRITE), before = persistedModeFlags;
      if ((mode & persistableModeFlags) != mode) return false;
      persistedModeFlags |= mode;
      if (persistedModeFlags != 0) persistedCreateTime = System.currentTimeMillis();
      return persistedModeFlags != before;
    }

    /** releasePersistableModes: whether what is persisted changed. */
    boolean releasePersistable(int modeFlags) {
      int before = persistedModeFlags;
      persistedModeFlags &= ~(modeFlags & (READ | WRITE));
      if (persistedModeFlags == 0) persistedCreateTime = INVALID_TIME;
      return persistedModeFlags != before;
    }

    /**
     * revokeModes, always with FLAG_GRANT_PERSISTABLE_URI_PERMISSION as its callers pass it: whether
     * what is persisted changed.
     */
    boolean revokeModes(int modeFlags, boolean includingOwners) {
      int mode = modeFlags & (READ | WRITE);
      persistableModeFlags &= ~mode;
      globalModeFlags &= ~mode;
      boolean changed = releasePersistable(mode);
      if (!includingOwners) return changed;
      if ((mode & READ) != 0) {
        for (Owner o : readOwners) o.read.remove(this);
        readOwners.clear();
      }
      if ((mode & WRITE) != 0) {
        for (Owner o : writeOwners) o.write.remove(this);
        writeOwners.clear();
      }
      return changed;
    }

    /** modeFlags == 0. */
    boolean unused() {
      return (globalModeFlags | ownedModeFlags() | persistedModeFlags) == 0;
    }
  }

  Owner newOwner() {
    return new Owner();
  }

  /** removeUriPermissionIfNeededLocked. */
  private void forgetIfUnused(Permission p) {
    if (!p.unused()) return;
    Map<GrantUri, Permission> perms = granted.get(p.targetUid);
    if (perms == null || perms.get(p.uri) != p) return;
    perms.remove(p.uri);
    if (perms.isEmpty()) granted.remove(p.targetUid);
  }

  // --- Checks ----------------------------------------------------------------------------------

  /** checkUriPermissionLocked: whether the uid was granted these modes (root may do everything). */
  boolean check(GrantUri grantUri, int uid, int modeFlags) {
    if (uid == ROOT_UID) return true;
    int minStrength = (modeFlags & PERSISTABLE) != 0 ? STRENGTH_PERSISTABLE : STRENGTH_OWNED;
    synchronized (granted) {
      load();
      Map<GrantUri, Permission> perms = granted.get(uid);
      if (perms == null) return false;
      Permission exact = perms.get(grantUri);
      if (exact != null && exact.getStrength(modeFlags) >= minStrength) return true;
      for (Permission p : perms.values()) {
        if (p.uri.prefix && grantUri.uri.isPathPrefixMatch(p.uri.uri) && p.getStrength(modeFlags) >= minStrength) return true;
      }
      return false;
    }
  }

  /**
   * checkContentUriPermissionFullUnlocked: the grants, and what the uid holds by the provider's
   * own permissions.
   */
  boolean checkFull(GrantUri grantUri, int uid, int modeFlags) {
    if (uid < 0) {
      throw new IllegalArgumentException("Uid must be positive for the content URI permission check of "
          + grantUri.uri.toSafeString());
    }
    if (!isContentUriWithAccessModeFlags(grantUri, modeFlags)) {
      throw new IllegalArgumentException("The URI must be a content URI and the mode flags must be at least read and/or"
          + " write for the content URI permission check of " + grantUri.uri.toSafeString());
    }
    if (uid == SYSTEM_UID || uid == ROOT_UID) return true;
    ProviderInfo pi = provider(grantUri);
    if (pi == null) {
      warn("No content provider found for content URI permission check: " + grantUri.uri.toSafeString());
      return false;
    }
    return checkHoldingPermissions(pi, grantUri, uid, modeFlags) || check(grantUri, uid, modeFlags);
  }

  private static boolean isContentUriWithAccessModeFlags(GrantUri grantUri, int modeFlags) {
    return Intent.isAccessUriMode(modeFlags) && "content".equals(grantUri.uri.getScheme());
  }

  private ProviderInfo provider(GrantUri grantUri) {
    if (HostFiles.AUTHORITY.equals(grantUri.uri.getAuthority())) return HostFiles.info();
    return grantUri.sourceUserId != 0 ? null : packages.providerForAuthority(grantUri.uri.getAuthority(), PROVIDER_FLAGS);
  }

  /** ActivityManager.checkComponentPermission without a component: root and system hold everything. */
  private boolean holds(String permission, int uid) {
    return uid == ROOT_UID || uid == SYSTEM_UID || packages.checkUidPermission(permission, uid) == 0;
  }

  /**
   * checkHoldingPermissionsInternalUnlocked: whether the uid may use the URI without a grant: it
   * is the provider's own, or the provider is exported and the uid holds its permissions, those
   * of a matching &lt;path-permission&gt; or none is asked; and a provider that decides itself
   * agrees.
   */
  private boolean checkHoldingPermissions(ProviderInfo pi, GrantUri grantUri, int uid, int modeFlags) {
    if (Thread.holdsLock(granted)) throw new IllegalStateException("Must never hold local mLock");
    if (pi.applicationInfo.uid == uid) return true;
    if (!pi.exported) return false;
    boolean readMet = (modeFlags & READ) == 0;
    boolean writeMet = (modeFlags & WRITE) == 0;
    if (!readMet && pi.readPermission != null && holds(pi.readPermission, uid)) readMet = true;
    if (!writeMet && pi.writePermission != null && holds(pi.writePermission, uid)) writeMet = true;
    boolean allowDefaultRead = pi.readPermission == null;
    boolean allowDefaultWrite = pi.writePermission == null;
    if (pi.pathPermissions != null) {
      String path = grantUri.uri.getPath();
      for (int i = pi.pathPermissions.length - 1; i >= 0 && (!readMet || !writeMet); i--) {
        PathPermission pp = pi.pathPermissions[i];
        if (!pp.match(path)) continue;
        if (!readMet && pp.getReadPermission() != null) {
          if (holds(pp.getReadPermission(), uid)) readMet = true;
          else allowDefaultRead = false;
        }
        if (!writeMet && pp.getWritePermission() != null) {
          if (holds(pp.getWritePermission(), uid)) writeMet = true;
          else allowDefaultWrite = false;
        }
      }
    }
    if (allowDefaultRead) readMet = true;
    if (allowDefaultWrite) writeMet = true;
    boolean forceMet = !pi.forceUriPermissions || providerCheck.allows(grantUri.uri, uid, modeFlags);
    return readMet && writeMet && forceMet;
  }

  /**
   * checkGrantUriPermissionUnlocked: the uid to give the permission to; -1 when there is nothing
   * to give (no access flag, not a content URI, the target needs none). A provider that does not
   * let its URIs be granted, a caller without access itself: SecurityException. Without a target
   * (null), only whether the caller may give it to someone.
   */
  private int checkGrant(int callingUid, String targetPkg, GrantUri grantUri, int modeFlags, int targetUid) {
    if (!isContentUriWithAccessModeFlags(grantUri, modeFlags)) return -1;
    if (callingUid == SYSTEM_UID || callingUid == ROOT_UID) {
      String authority = grantUri.uri.getAuthority();
      if (!"com.android.settings.files".equals(authority) && !"com.android.settings.module_licenses".equals(authority)) {
        warn("For security reasons, the system cannot issue a Uri permission grant to " + grantUri
            + "; use startActivityAsCaller() instead");
        return -1;
      }
    }
    ProviderInfo pi = provider(grantUri);
    if (pi == null) {
      warn("No content provider found for permission check: " + grantUri.uri.toSafeString());
      return -1;
    }
    if (targetPkg != null && targetUid < 0) return -1;
    boolean targetHoldsPermission = targetPkg != null ? checkHoldingPermissions(pi, grantUri, targetUid, modeFlags)
        : isPublic(pi, grantUri, modeFlags);
    // A provider that checks each item itself: each one is granted, no general access is assumed.
    if (pi.forceUriPermissions) targetHoldsPermission = false;
    boolean basicGrant = (modeFlags & (PERSISTABLE | PREFIX)) == 0;
    if (basicGrant && targetHoldsPermission) return -1;
    boolean grantAllowed = pi.grantUriPermissions;
    if (pi.uriPermissionPatterns != null && pi.uriPermissionPatterns.length > 0) {
      grantAllowed = false;
      for (PatternMatcher pattern : pi.uriPermissionPatterns) {
        if (pattern != null && pattern.match(grantUri.uri.getPath())) {
          grantAllowed = true;
          break;
        }
      }
    }
    if (!grantAllowed) {
      throw new SecurityException("Provider " + pi.packageName + "/" + pi.name
          + " does not allow granting of Uri permissions (uri " + grantUri + ")");
    }
    if (!checkHoldingPermissions(pi, grantUri, callingUid, modeFlags) && !check(grantUri, callingUid, modeFlags)) {
      throw new SecurityException("UID " + callingUid + " does not have permission to " + grantUri
          + ("android.permission.MANAGE_DOCUMENTS".equals(pi.readPermission)
              ? "; you could obtain access using ACTION_OPEN_DOCUMENT or related APIs" : ""));
    }
    return targetUid;
  }

  /** Without a target package: whether any application may use the URI, without any permission. */
  private static boolean isPublic(ProviderInfo pi, GrantUri grantUri, int modeFlags) {
    boolean read = (modeFlags & READ) != 0, write = (modeFlags & WRITE) != 0;
    if (!pi.exported || (read && pi.readPermission != null) || (write && pi.writePermission != null)) return false;
    if (pi.pathPermissions == null) return true;
    for (PathPermission pp : pi.pathPermissions) {
      if (pp == null || !pp.match(grantUri.uri.getPath())) continue;
      return !(read && pp.getReadPermission() != null) && !(write && pp.getWritePermission() != null);
    }
    return true;
  }

  /** checkGrantUriPermission without a target: SecurityException when the uid may not give what the URI names. */
  void checkMayGrant(int uid, Uri uri, int modeFlags) {
    checkGrant(uid, null, GrantUri.resolve(0, uri, modeFlags), modeFlags, -1);
  }

  /** grantUriPermissionFromOwner: the package may use the URI that `fromUid` gives it, while the owner keeps it. */
  void grantFromOwner(Owner owner, int fromUid, String targetPkg, Uri uri, int modeFlags) {
    grant(add(fromUid, targetPkg, uri, 0, modeFlags, packages.getPackageUid(targetPkg, 0, 0), null), owner);
  }

  /**
   * checkGrantUriPermissionFromIntent: what the intent gives `targetPkg` by its flags, for its
   * data and the URIs of its clip (those of the intents in it too); null for nothing.
   */
  Needed checkGrantFromIntent(Intent intent, int callingUid, String targetPkg) {
    return checkGrantFromIntent(callingUid, targetPkg, intent, intent != null ? intent.getFlags() : 0, null);
  }

  private Needed checkGrantFromIntent(int callingUid, String targetPkg, Intent intent, int mode, Needed needed) {
    if (targetPkg == null) throw new NullPointerException("targetPkg");
    if (intent == null) return null;
    int contentUserHint = intent.getContentUserHint();
    if (contentUserHint == -2) contentUserHint = 0;  // UserHandle.USER_CURRENT: the caller's user
    Uri data = intent.getData();
    ClipData clip = intent.getClipData();
    if (data == null && clip == null) return null;
    int targetUid = needed != null ? needed.targetUid : packages.getPackageUid(targetPkg, 0, 0);
    if (targetUid < 0) return null;
    if (data != null) needed = add(callingUid, targetPkg, data, contentUserHint, mode, targetUid, needed);
    if (clip != null) {
      for (int i = 0; i < clip.getItemCount(); i++) {
        Uri uri = clip.getItemAt(i).getUri();
        if (uri != null) {
          needed = add(callingUid, targetPkg, uri, contentUserHint, mode, targetUid, needed);
          continue;
        }
        Intent clipIntent = clip.getItemAt(i).getIntent();
        if (clipIntent == null) continue;
        Needed more = checkGrantFromIntent(callingUid, targetPkg, clipIntent, mode, needed);
        if (more != null) needed = more;
      }
    }
    return needed;
  }

  private Needed add(int callingUid, String targetPkg, Uri uri, int userHint, int mode, int targetUid, Needed needed) {
    GrantUri grantUri = GrantUri.resolve(userHint, uri, mode);
    if (checkGrant(callingUid, targetPkg, grantUri, mode, targetUid) <= 0) return needed;
    if (needed == null) needed = new Needed(targetPkg, targetUid, mode);
    needed.uris.add(grantUri);
    return needed;
  }

  // --- Grants and revocations --------------------------------------------------------------------

  /** grantUriPermissionUncheckedFromIntent: records what was checked, for the owner (null: global). */
  void grant(Needed needed, Owner owner) {
    if (needed == null || !Intent.isAccessUriMode(needed.flags)) return;
    synchronized (granted) {
      load();
      for (GrantUri uri : needed.uris) {
        ProviderInfo pi = provider(uri);
        if (pi == null) {
          warn("No content provider found for grant: " + uri.toSafeString());
          continue;
        }
        permission(pi.packageName, needed.targetPkg, needed.targetUid, uri).grantModes(needed.flags, owner);
        packages.grantImplicitAccess(needed.targetUid, pi.applicationInfo.uid);
      }
    }
  }

  /** findOrCreateUriPermissionLocked. */
  private Permission permission(String sourcePkg, String targetPkg, int targetUid, GrantUri uri) {
    return granted.computeIfAbsent(targetUid, k -> new HashMap<>())
        .computeIfAbsent(uri, k -> new Permission(sourcePkg, targetPkg, targetUid, k));
  }

  /**
   * revokeUriPermission: for a caller with access to the URI by itself, everything granted on it
   * and under it (the owned ones too unless one package is named); for another caller, only the
   * ownerless permissions it was given itself.
   */
  void revoke(String targetPackage, int callingUid, GrantUri grantUri, int modeFlags) {
    ProviderInfo pi = provider(grantUri);
    if (pi == null) {
      warn("No content provider found for permission revoke: " + grantUri.toSafeString());
      return;
    }
    boolean callerHolds = checkHoldingPermissions(pi, grantUri, callingUid, modeFlags);
    synchronized (granted) {
      load();
      boolean persistChanged = false;
      for (Integer uid : new ArrayList<>(granted.keySet())) {
        if (!callerHolds && uid != callingUid) continue;
        Map<GrantUri, Permission> perms = granted.get(uid);
        for (Iterator<Permission> it = perms.values().iterator(); it.hasNext();) {
          Permission p = it.next();
          if (targetPackage != null && !targetPackage.equals(p.targetPkg)) continue;
          if (p.uri.sourceUserId != grantUri.sourceUserId || !p.uri.uri.isPathPrefixMatch(grantUri.uri)) continue;
          persistChanged |= p.revokeModes(modeFlags, callerHolds && targetPackage == null);
          if (p.unused()) it.remove();
        }
        if (perms.isEmpty()) granted.remove(uid);
      }
      if (persistChanged) write();
    }
  }

  // --- What is persisted -------------------------------------------------------------------------

  /** takePersistableUriPermission, for the target's uid. */
  void takePersistable(int uid, int userId, Uri uri, int modeFlags) {
    synchronized (granted) {
      load();
      Permission exact = find(uid, new GrantUri(userId, uri, 0)), prefix = find(uid, new GrantUri(userId, uri, PREFIX));
      boolean exactValid = exact != null && (modeFlags & exact.persistableModeFlags) == modeFlags;
      boolean prefixValid = prefix != null && (modeFlags & prefix.persistableModeFlags) == modeFlags;
      if (!exactValid && !prefixValid) {
        throw new SecurityException("No persistable permission grants found for UID " + uid + " and Uri " + uri.toSafeString());
      }
      boolean changed = false;
      if (exactValid) changed |= exact.takePersistable(modeFlags);
      if (prefixValid) changed |= prefix.takePersistable(modeFlags);
      changed |= prune(uid);
      if (changed) write();
    }
  }

  /** releasePersistableUriPermission; `required`: one that was never granted is an error. */
  void releasePersistable(int uid, int userId, Uri uri, int modeFlags, boolean required) {
    synchronized (granted) {
      load();
      Permission exact = find(uid, new GrantUri(userId, uri, 0)), prefix = find(uid, new GrantUri(userId, uri, PREFIX));
      if (exact == null && prefix == null && required) {
        throw new SecurityException("No permission grants found for UID " + uid + " and Uri " + uri.toSafeString());
      }
      boolean changed = false;
      for (Permission p : new Permission[] {exact, prefix}) {
        if (p == null) continue;
        changed |= p.releasePersistable(modeFlags);
        forgetIfUnused(p);
      }
      if (changed) write();
    }
  }

  private Permission find(int uid, GrantUri uri) {
    Map<GrantUri, Permission> perms = granted.get(uid);
    return perms == null ? null : perms.get(uri);
  }

  /** maybePrunePersistedUriGrantsLocked: the oldest go beyond MAX_PERSISTED_URI_GRANTS for a uid. */
  private boolean prune(int uid) {
    Map<GrantUri, Permission> perms = granted.get(uid);
    if (perms == null || perms.size() < MAX_PERSISTED_URI_GRANTS) return false;
    List<Permission> persisted = new ArrayList<>();
    for (Permission p : perms.values()) if (p.persistedModeFlags != 0) persisted.add(p);
    int excess = persisted.size() - MAX_PERSISTED_URI_GRANTS;
    if (excess <= 0) return false;
    persisted.sort(Comparator.comparingLong(p -> p.persistedCreateTime));
    for (Permission p : persisted.subList(0, excess)) {
      p.releasePersistable(READ | WRITE);
      forgetIfUnused(p);
    }
    return true;
  }

  /** removeUriPermissionsForPackageLocked with `persistable` and `targetOnly`: nothing is left to the package. */
  void clear(String packageName) {
    removeForPackage(packageName, true);
  }

  /** removeUriPermissionsForPackageLocked: what the package was given and, unless `targetOnly`, what it gave. */
  private void removeForPackage(String packageName, boolean targetOnly) {
    synchronized (granted) {
      load();
      boolean changed = absent.removeIf(e -> e.targetPkg.equals(packageName) || (!targetOnly && e.sourcePkg.equals(packageName)));
      for (Integer uid : new ArrayList<>(granted.keySet())) {
        for (Permission p : new ArrayList<>(granted.get(uid).values())) {
          if (!p.targetPkg.equals(packageName) && (targetOnly || !p.sourcePkg.equals(packageName))) continue;
          changed |= p.revokeModes(READ | WRITE, true);
          forgetIfUnused(p);
        }
      }
      if (changed) write();
    }
  }

  /** The permissions `which` keeps. */
  List<Permission> permissions(java.util.function.Predicate<Permission> which) {
    List<Permission> out = new ArrayList<>();
    synchronized (granted) {
      load();
      for (Map<GrantUri, Permission> perms : granted.values()) {
        for (Permission p : perms.values()) if (which.test(p)) out.add(p);
      }
    }
    return out;
  }

  /** checkGrantUriPermissionUnlocked, for UriGrantsService. */
  int checkGrant(int callingUid, String targetPkg, Uri uri, int modeFlags, int userId) {
    int targetUid = packages.getPackageUid(targetPkg, 0, userId);
    return checkGrant(callingUid, targetPkg, new GrantUri(userId, uri, modeFlags), modeFlags, targetUid);
  }

  /** readGrantedUriPermissionsLocked, before the first use. */
  private void load() {
    if (loaded) return;
    loaded = true;
    for (UriGrantsFile.Entry e : file.read()) {
      GrantUri uri = new GrantUri(e.sourceUserId, e.uri, e.prefix ? PREFIX : 0);
      ProviderInfo pi = provider(uri);
      int targetUid = packages.getPackageUid(e.targetPkg, 0, 0);
      // An application is only installed here while it is the one launched: one that is not there may come back.
      if (pi == null || targetUid < 0) {
        absent.add(e);
        continue;
      }
      if (!e.sourcePkg.equals(pi.packageName)) {
        warn("Persisted grant for " + e.uri.toSafeString() + " had source " + e.sourcePkg + " but instead found " + pi.packageName);
        continue;
      }
      Permission p = permission(e.sourcePkg, e.targetPkg, targetUid, uri);
      p.persistableModeFlags = p.persistedModeFlags = e.modeFlags & (READ | WRITE);  // initPersistedModes
      p.persistedCreateTime = e.createdTime;
      packages.grantImplicitAccess(targetUid, pi.applicationInfo.uid);
    }
  }

  /** writeGrantedUriPermissions, at once (AOSP waits up to ten seconds). */
  private void write() {
    List<UriGrantsFile.Entry> entries = new ArrayList<>(absent);
    for (Map<GrantUri, Permission> perms : granted.values()) {
      for (Permission p : perms.values()) {
        if (p.persistedModeFlags == 0) continue;
        entries.add(new UriGrantsFile.Entry(p.uri.sourceUserId, p.sourcePkg, p.targetPkg, p.uri.uri, p.uri.prefix,
            p.persistedModeFlags, p.persistedCreateTime));
      }
    }
    file.write(entries);
  }

  private static void warn(String message) {
    System.err.println("W/UriGrantsManagerService: " + message);
  }
}
