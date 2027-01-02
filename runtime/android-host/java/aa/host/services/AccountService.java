package aa.host.services;

import aa.host.Reflect;
import android.accounts.Account;
import android.accounts.AuthenticatorDescription;
import android.accounts.IAccountManager;
import android.accounts.IAccountManagerResponse;
import android.content.ContentValues;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.database.Cursor;
import android.database.sqlite.SQLiteDatabase;
import android.os.Binder;
import android.os.Bundle;
import java.io.File;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Objects;

/**
 * The "account" service: a reduced port of AccountManagerService (android-17.0.0_r1).
 *
 * <p>Accounts live in AccountsDb's two SQLite databases, with its tables: the CE one
 * (/data/system_ce/0/accounts_ce.db: accounts with their password, authtokens, extras) and the DE
 * one (/data/system_de/0/accounts_de.db: accounts with their previous name, visibility). The
 * authenticators are those AccountAuthenticatorCache finds: services of the application answering
 * android.accounts.AccountAuthenticator, described by their android.accounts.AccountAuthenticator
 * meta-data. Visibility is resolved as resolveAccountVisibility does, and changes send
 * LOGIN_ACCOUNTS_CHANGED and VISIBLE_ACCOUNTS_CHANGED as the system does.
 *
 * <p>Reductions (single process, single application): only the running APK's authenticators are
 * known, so an account of another application's type stays in the databases but is listed to no
 * one (the authenticator is "not installed"; AOSP would also purge it in validateAccounts, which is
 * not done so that another run keeps it). Every application runs as uid 10000, so "same uid as the
 * authenticator" is decided by package name, and signatures of different packages are never
 * compared (SIGNATURE_CHECK_MISMATCH). The two databases are not attached into one connection.
 *
 * <p>The operations that ask the authenticator (addAccount, getAuthToken, confirmCredentials,
 * removeAccount…) are AccountManagerService.Session: the authenticator's service is bound
 * (BIND_AUTO_CREATE, {@link ActiveServices}), called as system_server calls it (the system's
 * calling identity, which its ACCOUNT_MANAGER check requires), and its answer goes back to the
 * caller's response; a type without authenticator gives "bind failure" as in AOSP. Not ported:
 * the session bundles of startAddAccountSession (encrypted by AOSP), the token cache of custom
 * tokens, GrantCredentialsPermissionActivity and ChooseAccountActivity (system screens).
 */
public final class AccountService extends IAccountManager.Stub {
  // AccountManager constants.
  private static final int VISIBILITY_UNDEFINED = 0;
  private static final int VISIBILITY_VISIBLE = 1;
  private static final int VISIBILITY_USER_MANAGED_VISIBLE = 2;
  private static final int VISIBILITY_NOT_VISIBLE = 3;
  private static final int VISIBILITY_USER_MANAGED_NOT_VISIBLE = 4;
  private static final String KEY_LEGACY_VISIBLE = "android:accounts:key_legacy_visible";
  private static final String KEY_LEGACY_NOT_VISIBLE = "android:accounts:key_legacy_not_visible";
  private static final String ACTION_AUTHENTICATOR_INTENT = "android.accounts.AccountAuthenticator";
  private static final String AUTHENTICATOR_META_DATA_NAME = "android.accounts.AccountAuthenticator";
  private static final String AUTHENTICATOR_ATTRIBUTES_NAME = "account-authenticator";
  private static final String LOGIN_ACCOUNTS_CHANGED_ACTION = "android.accounts.LOGIN_ACCOUNTS_CHANGED";
  private static final String ACTION_VISIBLE_ACCOUNTS_CHANGED = "android.accounts.action.VISIBLE_ACCOUNTS_CHANGED";
  private static final String ACTION_ACCOUNT_REMOVED = "android.accounts.action.ACCOUNT_REMOVED";
  private static final String KEY_ACCOUNT_NAME = "authAccount";
  private static final String KEY_ACCOUNT_TYPE = "accountType";
  private static final int ERROR_CODE_REMOTE_EXCEPTION = 1;
  private static final int ERROR_CODE_UNSUPPORTED_OPERATION = 6;
  // Intent flags.
  private static final int FLAG_RECEIVER_REGISTERED_ONLY = 0x40000000;
  private static final int FLAG_RECEIVER_REGISTERED_ONLY_BEFORE_BOOT = 0x04000000;
  private static final int FLAG_RECEIVER_INCLUDE_BACKGROUND = 0x01000000;
  // AccountManagerService limits and constants.
  private static final int MAXIMUM_PASSWORD_LENGTH = 1000 * 1000;
  private static final int SYSTEM_UID = 1000;
  private static final int O = 26;
  private static final int PERMISSION_GRANTED = 0;
  private static final int SIGNATURE_CHECK_MISMATCH = 0;
  private static final int SIGNATURE_CHECK_UID_MATCH = 2;
  // XmlPullParser events.
  private static final int END_DOCUMENT = 1;
  private static final int START_TAG = 2;

  private static final String CE_PATH = "/data/system_ce/0/accounts_ce.db";
  private static final String DE_PATH = "/data/system_de/0/accounts_de.db";

  private final PackageService packages;
  private final ActivityService activity;
  private final Object lock = new Object();
  private SQLiteDatabase ce;
  private SQLiteDatabase de;
  private List<AuthenticatorDescription> authenticators;
  /** The authenticator service of each account type (RegisteredServicesCache.ServiceInfo.componentName). */
  private final Map<String, android.content.ComponentName> authenticatorComponents = new HashMap<>();
  /** mReceiversForType: account type (null for all) to package to listener count. */
  private final Map<String, Map<String, Integer>> receiversForType = new HashMap<>();

  public AccountService(PackageService packages, ActivityService activity) {
    this.packages = packages;
    this.activity = activity;
    packages.changes.onAnyChange(() -> {  // invalidateCache: read again when asked for
      synchronized (lock) {
        authenticators = null;
        authenticatorComponents.clear();
      }
    });
    packages.changes.onRemoval(this::packageRemoved);
  }

  // --- A package that left ----------------------------------------------------------------

  /** AccountsDb.META_KEY_FOR_AUTHENTICATOR_UID_FOR_TYPE_PREFIX: the uid of the authenticator that made the accounts of a type. */
  private static final String META_AUTH_UID = "auth_uid_for_type:";

  /** insertOrReplaceMetaAuthTypeAndUid. */
  private void rememberAuthenticator(String type) {
    AuthenticatorDescription d = authenticatorFor(type);
    if (d == null) return;
    de.execSQL("INSERT OR REPLACE INTO meta (key, value) VALUES (?, ?)",
        new Object[] {META_AUTH_UID + type, Integer.toString(packages.getPackageUid(d.packageName, 0, 0))});
  }

  /**
   * removeVisibilityValuesForPackage, then validateAccountsInternal: the accounts of a type go with the uid of its authenticator.
   * Not at a uid that is another now, as Android does: here an image that changes gives its packages others.
   */
  private void packageRemoved(PackageChanges.Removal removal) {
    synchronized (receiversForType) {
      for (Map<String, Integer> receivers : receiversForType.values()) receivers.remove(removal.packageName);
    }
    List<Account> obsolete = new ArrayList<>();
    synchronized (lock) {
      if (ce == null && !new File(DE_PATH).isFile()) return;
      open();
      de.delete("visibility", "_package=?", new String[] {removal.packageName});
      if (removal.uidGone) {
        authenticators = null;
        authenticatorComponents.clear();
        for (Account account : accountsOfType(null)) {
          String uid = queryString(de, "SELECT value FROM meta WHERE key=?", META_AUTH_UID + account.type);
          if (Integer.toString(removal.uid).equals(uid) && authenticatorFor(account.type) == null) obsolete.add(account);
        }
      }
      invalidateAccountsCaches();
    }
    for (Account account : obsolete) {
      System.err.println("W/AccountManagerService: deleting account " + account.toSafeString() + " because type " + account.type
          + "'s registered authenticator no longer exist.");
      removeAccountInternal(account);
    }
    synchronized (lock) {
      for (Account account : obsolete) de.delete("meta", "key=?", new String[] {META_AUTH_UID + account.type});
    }
  }

  // --- Databases (AccountsDb) ----------------------------------------------------------

  private void open() {
    if (ce != null) return;
    File ceFile = new File(CE_PATH);
    File deFile = new File(DE_PATH);
    ceFile.getParentFile().mkdirs();
    deFile.getParentFile().mkdirs();
    SQLiteDatabase c = SQLiteDatabase.openOrCreateDatabase(ceFile, null);
    if (c.getVersion() == 0) {
      // CeDatabaseHelper.onCreate, version 10.
      c.execSQL("CREATE TABLE accounts ( _id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL, "
          + "type TEXT NOT NULL, password TEXT, UNIQUE(name,type))");
      c.execSQL("CREATE TABLE authtokens (  _id INTEGER PRIMARY KEY AUTOINCREMENT,  accounts_id INTEGER NOT NULL, "
          + "type TEXT NOT NULL,  authtoken TEXT,  UNIQUE (accounts_id,type))");
      c.execSQL("CREATE TABLE extras ( _id INTEGER PRIMARY KEY AUTOINCREMENT, accounts_id INTEGER, "
          + "key TEXT NOT NULL, value TEXT, UNIQUE(accounts_id,key))");
      c.execSQL(" CREATE TRIGGER accountsDelete DELETE ON accounts BEGIN   DELETE FROM authtokens"
          + "     WHERE accounts_id=OLD._id ;   DELETE FROM extras     WHERE accounts_id=OLD._id ; END");
      c.setVersion(10);
    }
    SQLiteDatabase d = SQLiteDatabase.openOrCreateDatabase(deFile, null);
    if (d.getVersion() == 0) {
      // DeDatabaseHelper.onCreate, version 3 (grants, shared accounts and debug tables left out).
      d.execSQL("CREATE TABLE accounts ( _id INTEGER PRIMARY KEY, name TEXT NOT NULL, type TEXT NOT NULL, "
          + "previous_name TEXT, last_password_entry_time_millis_epoch INTEGER DEFAULT 0, UNIQUE(name,type))");
      d.execSQL("CREATE TABLE meta ( key TEXT PRIMARY KEY NOT NULL, value TEXT)");
      d.execSQL("CREATE TABLE visibility ( accounts_id INTEGER NOT NULL, _package TEXT NOT NULL, value INTEGER, "
          + "PRIMARY KEY(accounts_id,_package))");
      d.execSQL(" CREATE TRIGGER accountsDeleteVisibility DELETE ON accounts BEGIN   DELETE FROM visibility"
          + "     WHERE accounts_id=OLD._id ; END");
      d.setVersion(3);
    }
    ce = c;
    de = d;
  }

  private long findDeAccountId(Account account) {
    return queryLong(de, "SELECT _id FROM accounts WHERE name=? AND type=?", account.name, account.type);
  }

  private long findCeAccountId(Account account) {
    return queryLong(ce, "SELECT _id FROM accounts WHERE name=? AND type=?", account.name, account.type);
  }

  private static long queryLong(SQLiteDatabase db, String sql, String... args) {
    Cursor c = db.rawQuery(sql, args);
    try {
      return c.moveToNext() ? c.getLong(0) : -1;
    } finally {
      c.close();
    }
  }

  private static String queryString(SQLiteDatabase db, String sql, String... args) {
    Cursor c = db.rawQuery(sql, args);
    try {
      return c.moveToNext() ? c.getString(0) : null;
    } finally {
      c.close();
    }
  }

  /** accountCache: the accounts of a type (all types for null), in insertion order. */
  private List<Account> accountsOfType(String type) {
    List<Account> out = new ArrayList<>();
    Cursor c = type == null
        ? de.rawQuery("SELECT name, type FROM accounts ORDER BY _id", null)
        : de.rawQuery("SELECT name, type FROM accounts WHERE type=? ORDER BY _id", new String[] {type});
    try {
      while (c.moveToNext()) out.add(new Account(c.getString(0), c.getString(1)));
    } finally {
      c.close();
    }
    return out;
  }

  private Map<String, Integer> storedVisibility(Account account) {
    Map<String, Integer> out = new HashMap<>();
    long id = findDeAccountId(account);
    if (id < 0) return out;
    Cursor c = de.rawQuery("SELECT _package, value FROM visibility WHERE accounts_id=?", new String[] {Long.toString(id)});
    try {
      while (c.moveToNext()) out.put(c.getString(0), (int) c.getLong(1));
    } finally {
      c.close();
    }
    return out;
  }

  /**
   * AccountManager.invalidateLocalAccountsDataCaches and invalidateLocalAccountUserDataCaches as
   * system_server runs them: the nonces of cache_key.system_server.accounts_data and
   * .account_user_data, in the system's shared memory (an application gets "write permission
   * denied").
   */
  private static void invalidateAccountsCaches() {
    SystemCaches.invalidate("accounts_data");
  }

  private static void invalidateUserDataCaches() {
    SystemCaches.invalidate("account_user_data");
  }

  // --- Authenticators (AccountAuthenticatorCache) ---------------------------------------

  /**
   * RegisteredServicesCache.generateServicesMap and AccountAuthenticatorCache.parseServiceAttributes:
   * the &lt;account-authenticator&gt; of each authenticator service, in the resources of its
   * package, reached through the system context as AOSP's caches do: it is there from the start,
   * when this process's Application may not be made yet (an application process can come first).
   */
  private List<AuthenticatorDescription> authenticators() {
    if (authenticators != null) return authenticators;
    List<ServiceInfo> services = packages.servicesForAction(ACTION_AUTHENTICATOR_INTENT);
    List<AuthenticatorDescription> out = new ArrayList<>();
    if (services.isEmpty()) {
      authenticators = out;
      return out;
    }
    Object context = android.app.ActivityThread.currentSystemContext();
    Object system = Reflect.callStatic(Reflect.type("android.content.res.Resources"), "getSystem");
    // com.android.internal.R.styleable.AccountAuthenticator, in attribute id order.
    String[] names = {"icon", "label", "smallIcon", "accountType", "accountPreferences", "customTokens"};
    int[] ids = new int[names.length];
    for (int i = 0; i < names.length; i++) {
      ids[i] = (Integer) Reflect.call(system, "getIdentifier", names[i], "attr", "android");
    }
    int[] sorted = ids.clone();
    Arrays.sort(sorted);
    for (ServiceInfo si : services) {
      if (si.metaData == null || !si.metaData.containsKey(AUTHENTICATOR_META_DATA_NAME)) continue;
      int xml = si.metaData.getInt(AUTHENTICATOR_META_DATA_NAME);
      if (xml == 0) continue;
      final Object res2;
      try {
        res2 = Reflect.call(Reflect.call(context, "createPackageContext", si.packageName, 0), "getResources");
      } catch (RuntimeException e) {
        System.err.println("W/Account: Unable to load resources for pacakge " + si.packageName + ": " + e);
        continue;
      }
      org.xmlpull.v1.XmlPullParser parser = (org.xmlpull.v1.XmlPullParser) Reflect.call(res2, "getXml", xml);
      try {
        int event = parser.next();
        while (event != END_DOCUMENT && event != START_TAG) event = parser.next();
        if (!AUTHENTICATOR_ATTRIBUTES_NAME.equals(parser.getName())) {
          System.err.println("W/Account: Meta-data does not start with " + AUTHENTICATOR_ATTRIBUTES_NAME + " tag");
          continue;
        }
        Object sa = Reflect.call(res2, "obtainAttributes", parser, sorted);
        try {
          String type = (String) Reflect.call(sa, "getString", Arrays.binarySearch(sorted, ids[3]));
          int label = (Integer) Reflect.call(sa, "getResourceId", Arrays.binarySearch(sorted, ids[1]), 0);
          int icon = (Integer) Reflect.call(sa, "getResourceId", Arrays.binarySearch(sorted, ids[0]), 0);
          int small = (Integer) Reflect.call(sa, "getResourceId", Arrays.binarySearch(sorted, ids[2]), 0);
          int prefs = (Integer) Reflect.call(sa, "getResourceId", Arrays.binarySearch(sorted, ids[4]), 0);
          boolean custom = (Boolean) Reflect.call(sa, "getBoolean", Arrays.binarySearch(sorted, ids[5]), false);
          if (type == null || type.isEmpty()) continue;
          out.add(new AuthenticatorDescription(type, si.packageName, label, icon, small, prefs, custom));
          authenticatorComponents.put(type, new android.content.ComponentName(si.packageName, si.name));
        } finally {
          Reflect.call(sa, "recycle");
        }
      } catch (org.xmlpull.v1.XmlPullParserException | java.io.IOException e) {
        System.err.println("W/Account: Unable to load resources for pacakge " + si.packageName + ": " + e);
      } finally {
        Reflect.call(parser, "close");
      }
    }
    authenticators = out;
    return out;
  }

  private AuthenticatorDescription authenticatorFor(String type) {
    for (AuthenticatorDescription d : authenticators()) {
      if (d.type.equals(type)) return d;
    }
    return null;
  }

  private static boolean isSystem(int uid) {
    return uid == SYSTEM_UID || uid == 0;
  }

  /**
   * The package of a uid: "android" for the system, else the one PackageManager names for it (the
   * application, or a package of the image in its own process: GmsCore adding its com.google
   * account, ADR-012).
   */
  private String packageOf(int uid) {
    if (isSystem(uid)) return "android";
    String[] names = packages.getPackagesForUid(uid);
    if (names == null) return packages.packageName();
    // getPackageNameForUid: of several packages, the one with the oldest target SDK.
    String oldest = names[0];
    int version = Integer.MAX_VALUE;
    for (String name : names.length > 1 ? names : new String[0]) {
      android.content.pm.ApplicationInfo ai = packages.getApplicationInfo(name, 0, 0);
      if (ai != null && ai.targetSdkVersion < version) {
        version = ai.targetSdkVersion;
        oldest = name;
      }
    }
    return oldest;
  }

  /** getTypesForCaller: every known type if otherwise permitted, else those the caller authenticates. */
  private List<String> typesForCaller(int callingUid, boolean otherwisePermitted) {
    List<String> types = new ArrayList<>();
    for (AuthenticatorDescription d : authenticators()) {
      // AOSP: the authenticator's uid has the caller's signature (checkSignatures); here, the
      // authenticator's package runs as the caller's uid (signatures are not compared).
      if (otherwisePermitted || (!isSystem(callingUid) && packages.getPackageUid(d.packageName, 0, 0) == callingUid)) {
        types.add(d.type);
      }
    }
    return types;
  }

  private boolean isAccountManagedByCaller(String type, int callingUid) {
    return type != null && typesForCaller(callingUid, false).contains(type);
  }

  /** checkPackageSignature, packages compared by name (signatures are not compared here). */
  private int checkPackageSignature(String type, String packageName) {
    AuthenticatorDescription d = type == null ? null : authenticatorFor(type);
    if (d != null && d.packageName.equals(packageName)) return SIGNATURE_CHECK_UID_MATCH;
    return SIGNATURE_CHECK_MISMATCH;
  }

  private boolean permitted(String packageName, String permission) {
    return packages.checkPermission(permission, packageName, 0) == PERMISSION_GRANTED;
  }

  private boolean canCallerAccessPackage(String packageName) {
    return "android".equals(packageName) || packages.getPackageUid(packageName, 0, 0) != -1;
  }

  private static boolean isVisible(int visibility) {
    return visibility == VISIBILITY_VISIBLE || visibility == VISIBILITY_USER_MANAGED_VISIBLE;
  }

  private int visibilityFromCache(Account account, String packageName) {
    Integer v = storedVisibility(account).get(packageName);
    return v != null ? v : VISIBILITY_UNDEFINED;
  }

  /** resolveAccountVisibility: never VISIBILITY_UNDEFINED. */
  private int resolveAccountVisibility(Account account, String packageName) {
    Objects.requireNonNull(packageName, "packageName cannot be null");
    if ("android".equals(packageName)) return VISIBILITY_VISIBLE;  // system visibility cannot be restricted
    if (packages.getPackageUid(packageName, 0, 0) == -1) return VISIBILITY_NOT_VISIBLE;
    int signature = checkPackageSignature(account.type, packageName);
    if (signature == SIGNATURE_CHECK_UID_MATCH) return VISIBILITY_VISIBLE;
    int visibility = visibilityFromCache(account, packageName);
    if (visibility != VISIBILITY_UNDEFINED) return visibility;
    boolean privileged = permitted(packageName, "android.permission.GET_ACCOUNTS_PRIVILEGED");
    boolean preO = packages.getTargetSdkVersion(packageName) < O;
    if (signature != SIGNATURE_CHECK_MISMATCH
        || (preO && permitted(packageName, "android.permission.GET_ACCOUNTS"))
        || (permitted(packageName, "android.permission.READ_CONTACTS") && accountTypeManagesContacts(account.type))
        || privileged) {
      visibility = visibilityFromCache(account, KEY_LEGACY_VISIBLE);
      return visibility != VISIBILITY_UNDEFINED ? visibility : VISIBILITY_USER_MANAGED_VISIBLE;
    }
    visibility = visibilityFromCache(account, KEY_LEGACY_NOT_VISIBLE);
    return visibility != VISIBILITY_UNDEFINED ? visibility : VISIBILITY_USER_MANAGED_NOT_VISIBLE;
  }

  private boolean accountTypeManagesContacts(String type) {
    AuthenticatorDescription d = type == null ? null : authenticatorFor(type);
    return d != null && permitted(d.packageName, "android.permission.WRITE_CONTACTS");
  }

  /** getAccountsFromCache and filterAccounts for the visible types. */
  private Account[] accountsFor(List<String> types, String packageName, boolean includeManagedNotVisible) {
    List<Account> out = new ArrayList<>();
    synchronized (lock) {
      open();
      for (String type : types) {
        for (Account a : accountsOfType(type)) {
          int v = resolveAccountVisibility(a, packageName);
          if (isVisible(v) || (includeManagedNotVisible && v == VISIBILITY_USER_MANAGED_NOT_VISIBLE)) out.add(a);
        }
      }
    }
    return out.toArray(new Account[0]);
  }

  // --- Notifications of changes ----------------------------------------------------------

  private void sendAccountsChangedBroadcast() {
    Intent intent = new Intent(LOGIN_ACCOUNTS_CHANGED_ACTION);
    intent.setFlags(FLAG_RECEIVER_REGISTERED_ONLY_BEFORE_BOOT | FLAG_RECEIVER_INCLUDE_BACKGROUND);
    activity.sendSystemBroadcast(intent);
  }

  private void notifyPackage(String packageName) {
    Intent intent = new Intent(ACTION_VISIBLE_ACCOUNTS_CHANGED);
    intent.setPackage(packageName);
    intent.setFlags(FLAG_RECEIVER_REGISTERED_ONLY);
    activity.sendSystemBroadcast(intent);
  }

  private void sendAccountRemovedBroadcast(Account account, String packageName) {
    Intent intent = new Intent(ACTION_ACCOUNT_REMOVED);
    intent.setFlags(FLAG_RECEIVER_INCLUDE_BACKGROUND);
    intent.setPackage(packageName);
    intent.putExtra(KEY_ACCOUNT_NAME, account.name);
    intent.putExtra(KEY_ACCOUNT_TYPE, account.type);
    activity.sendSystemBroadcast(intent);
  }

  /** getRequestingPackages: the packages listening to the account's type, with their visibility. */
  private Map<String, Integer> requestingPackages(Account account) {
    Map<String, Integer> out = new HashMap<>();
    synchronized (receiversForType) {
      for (String type : new String[] {account.type, null}) {
        Map<String, Integer> receivers = receiversForType.get(type);
        if (receivers != null) {
          for (String p : receivers.keySet()) out.put(p, null);
        }
      }
    }
    for (String p : new ArrayList<>(out.keySet())) out.put(p, resolveAccountVisibility(account, p));
    return out;
  }

  /** getAccountRemovedReceivers: packages with a manifest receiver of ACCOUNT_REMOVED that saw the account. */
  private List<String> accountRemovedReceivers(Account account) {
    List<String> out = new ArrayList<>();
    Intent intent = new Intent(ACTION_ACCOUNT_REMOVED);
    intent.setFlags(FLAG_RECEIVER_INCLUDE_BACKGROUND);
    for (Object o : packages.queryIntentReceivers(intent, null, 0, 0).getList()) {
      String p = ((android.content.pm.ResolveInfo) o).activityInfo.applicationInfo.packageName;
      if (isVisible(resolveAccountVisibility(account, p)) && !out.contains(p)) out.add(p);
    }
    return out;
  }

  /** Called under the lock: the visibilities are read in the databases. */
  private void sendNotificationAccountUpdated(Account account) {
    for (Map.Entry<String, Integer> e : requestingPackages(account).entrySet()) {
      if (e.getValue() != VISIBILITY_NOT_VISIBLE && e.getValue() != VISIBILITY_USER_MANAGED_NOT_VISIBLE) {
        notifyPackage(e.getKey());
      }
    }
  }

  // --- IAccountManager: reading -----------------------------------------------------------

  @Override
  public AuthenticatorDescription[] getAuthenticatorTypes(int userId) {
    int callingUid = Binder.getCallingUid();
    if (userId != 0 && !isSystem(callingUid)) {
      throw new SecurityException(String.format("User %s tying to get authenticator types for %s", 0, userId));
    }
    synchronized (lock) {
      return authenticators().toArray(new AuthenticatorDescription[0]);
    }
  }

  @Override
  public Account[] getAccountsAsUser(String type, int userId, String opPackageName) {
    return accountsAsUserForPackage(type, userId, opPackageName, false);
  }

  private Account[] accountsAsUserForPackage(String type, int userId, String packageName, boolean includeManagedNotVisible) {
    int callingUid = Binder.getCallingUid();
    if (userId != 0 && !isSystem(callingUid)) {
      throw new SecurityException("User 0 trying to get account for " + userId);
    }
    List<String> visible;
    synchronized (lock) {
      visible = typesForCaller(callingUid, true);
    }
    if (visible.isEmpty() || (type != null && !visible.contains(type))) return new Account[0];
    if (type != null) visible = List.of(type);
    return accountsFor(visible, packageName != null ? packageName : packageOf(callingUid), includeManagedNotVisible);
  }

  @Override
  public Account[] getAccountsForPackage(String packageName, int uid, String opPackageName) {
    int callingUid = Binder.getCallingUid();
    if (!isSystem(callingUid)) {
      throw new SecurityException("getAccountsForPackage() called from unauthorized uid " + callingUid
          + " with uid=" + uid);
    }
    return accountsAsUserForPackage(null, 0, packageName, true);
  }

  @Override
  public Account[] getAccountsByTypeForPackage(String type, String packageName, String opPackageName) {
    int callingUid = Binder.getCallingUid();
    if (packages.getPackageUid(packageName, 0, 0) == -1) return new Account[0];
    synchronized (lock) {
      if (!isSystem(callingUid) && type != null && !isAccountManagedByCaller(type, callingUid)) return new Account[0];
    }
    if (!isSystem(callingUid) && type == null) return accountsAsUserForPackage(null, 0, packageName, false);
    return accountsAsUserForPackage(type, 0, packageName, true);
  }

  @Override
  public String getPassword(Account account) {
    int callingUid = Binder.getCallingUid();
    if (account == null) throw new IllegalArgumentException("account is null");
    synchronized (lock) {
      if (!isAccountManagedByCaller(account.type, callingUid)) {
        throw new SecurityException(
            String.format("uid %s cannot get secrets for accounts of type: %s", callingUid, account.type));
      }
      open();
      return queryString(ce, "SELECT password FROM accounts WHERE name=? AND type=?", account.name, account.type);
    }
  }

  @Override
  public String getPreviousName(Account account) {
    Objects.requireNonNull(account, "account cannot be null");
    synchronized (lock) {
      open();
      return queryString(de, "SELECT previous_name FROM accounts WHERE name=? AND type=?", account.name, account.type);
    }
  }

  @Override
  public String getUserData(Account account, String key) {
    int callingUid = Binder.getCallingUid();
    Objects.requireNonNull(account, "account cannot be null");
    Objects.requireNonNull(key, "key cannot be null");
    synchronized (lock) {
      if (!isAccountManagedByCaller(account.type, callingUid)) {
        throw new SecurityException(
            String.format("uid %s cannot get user data for accounts of type: %s", callingUid, account.type));
      }
      open();
      long id = findCeAccountId(account);
      if (id < 0) return null;
      return queryString(ce, "SELECT value FROM extras WHERE accounts_id=? AND key=?", Long.toString(id), key);
    }
  }

  @Override
  public String peekAuthToken(Account account, String authTokenType) {
    int callingUid = Binder.getCallingUid();
    Objects.requireNonNull(account, "account cannot be null");
    Objects.requireNonNull(authTokenType, "authTokenType cannot be null");
    synchronized (lock) {
      if (!isAccountManagedByCaller(account.type, callingUid)) {
        throw new SecurityException(String.format(
            "uid %s cannot peek the authtokens associated with accounts of type: %s", callingUid, account.type));
      }
      open();
      long id = findCeAccountId(account);
      if (id < 0) return null;
      return queryString(ce, "SELECT authtoken FROM authtokens WHERE accounts_id=? AND type=?", Long.toString(id),
          authTokenType);
    }
  }

  @Override
  public int getAccountVisibility(Account account, String packageName) {
    Objects.requireNonNull(account, "account cannot be null");
    Objects.requireNonNull(packageName, "packageName cannot be null");
    int callingUid = Binder.getCallingUid();
    synchronized (lock) {
      if (!isAccountManagedByCaller(account.type, callingUid) && !isSystem(callingUid)) {
        throw new SecurityException(
            String.format("uid %s cannot get secrets for accounts of type: %s", callingUid, account.type));
      }
      open();
      if (KEY_LEGACY_VISIBLE.equals(packageName)) {
        int v = visibilityFromCache(account, packageName);
        return v != VISIBILITY_UNDEFINED ? v : VISIBILITY_USER_MANAGED_VISIBLE;
      }
      if (KEY_LEGACY_NOT_VISIBLE.equals(packageName)) {
        int v = visibilityFromCache(account, packageName);
        return v != VISIBILITY_UNDEFINED ? v : VISIBILITY_USER_MANAGED_NOT_VISIBLE;
      }
      if (!canCallerAccessPackage(packageName)) return VISIBILITY_NOT_VISIBLE;
      return resolveAccountVisibility(account, packageName);
    }
  }

  @Override
  public Map getPackagesAndVisibilityForAccount(Account account) {
    Objects.requireNonNull(account, "account cannot be null");
    int callingUid = Binder.getCallingUid();
    synchronized (lock) {
      if (!isAccountManagedByCaller(account.type, callingUid) && !isSystem(callingUid)) {
        throw new SecurityException(String.format("uid %s cannot get secrets for account %s", callingUid, account));
      }
      open();
      return storedVisibility(account);
    }
  }

  @Override
  public Map getAccountsAndVisibilityForPackage(String packageName, String accountType) {
    int callingUid = Binder.getCallingUid();
    boolean system = isSystem(callingUid);
    synchronized (lock) {
      List<String> managed = typesForCaller(callingUid, system);
      if ((accountType != null && !managed.contains(accountType)) || (accountType == null && !system)) {
        throw new SecurityException("getAccountsAndVisibilityForPackage() called from unauthorized uid "
            + callingUid + " with packageName=" + packageName);
      }
      if (accountType != null) managed = List.of(accountType);
      Map<Account, Integer> out = new LinkedHashMap<>();
      if (!canCallerAccessPackage(packageName)) return out;
      open();
      for (String type : managed) {
        for (Account a : accountsOfType(type)) out.put(a, resolveAccountVisibility(a, packageName));
      }
      return out;
    }
  }

  @Override
  public boolean someUserHasAccount(Account account) {
    if (!isSystem(Binder.getCallingUid())) {
      throw new SecurityException("Only system can check for accounts across users");
    }
    synchronized (lock) {
      open();
      return findDeAccountId(account) >= 0;
    }
  }

  // --- IAccountManager: writing -----------------------------------------------------------

  @Override
  public boolean addAccountExplicitly(Account account, String password, Bundle extras, String opPackageName) {
    return addAccountExplicitlyWithVisibility(account, password, extras, null, opPackageName);
  }

  @Override
  public boolean addAccountExplicitlyWithVisibility(Account account, String password, Bundle extras,
      Map packageToVisibility, String opPackageName) {
    Bundle.setDefusable(extras, true);
    int callingUid = Binder.getCallingUid();
    Objects.requireNonNull(account, "account cannot be null");
    synchronized (lock) {
      if (!isAccountManagedByCaller(account.type, callingUid)) {
        throw new SecurityException(String.format(
            "uid=%s, package=%s cannot explicitly add accounts of type: %s", callingUid, opPackageName, account.type));
      }
      if (account.name != null && account.name.length() > 200) return false;
      if (account.type != null && account.type.length() > 200) return false;
      if (password != null && password.length() > MAXIMUM_PASSWORD_LENGTH) return false;
      open();
      if (findCeAccountId(account) >= 0) {
        System.err.println("W/AccountManagerService: insertAccountIntoDatabase: " + account.toSafeString()
            + ", skipping since the account already exists");
        return false;
      }
      if (queryLong(de, "SELECT COUNT(*) FROM accounts") > 100) return false;
      ce.beginTransaction();
      try {
        ContentValues v = new ContentValues();
        v.put("name", account.name);
        v.put("type", account.type);
        v.put("password", password);
        long id = ce.insert("accounts", "name", v);
        if (id < 0) return false;
        ContentValues dv = new ContentValues();
        dv.put("_id", Long.valueOf(id));
        dv.put("name", account.name);
        dv.put("type", account.type);
        if (de.insert("accounts", "name", dv) < 0) return false;
        if (extras != null) {
          for (String key : extras.keySet()) {
            ContentValues e = new ContentValues();
            e.put("key", key);
            e.put("accounts_id", Long.valueOf(id));
            e.put("value", extras.getString(key));
            if (ce.insert("extras", "key", e) < 0) {
              de.delete("accounts", "_id=?", new String[] {Long.toString(id)});
              return false;
            }
            invalidateUserDataCaches();
          }
        }
        if (packageToVisibility != null) {
          for (Object o : packageToVisibility.entrySet()) {
            Map.Entry<?, ?> e = (Map.Entry<?, ?>) o;
            setVisibilityLocked(account, (String) e.getKey(), (Integer) e.getValue(), false, callingUid);
          }
        }
        ce.setTransactionSuccessful();
      } finally {
        ce.endTransaction();
      }
      rememberAuthenticator(account.type);
      invalidateAccountsCaches();
      sendNotificationAccountUpdated(account);
    }
    System.err.println("I/AccountManagerService: callingUid=" + callingUid + ", userId=0 added account");
    sendAccountsChangedBroadcast();
    return true;
  }

  @Override
  public boolean removeAccountExplicitly(Account account) {
    int callingUid = Binder.getCallingUid();
    if (account == null) return false;
    synchronized (lock) {
      if (!isAccountManagedByCaller(account.type, callingUid)) {
        throw new SecurityException(
            String.format("uid %s cannot explicitly remove accounts of type: %s", callingUid, account.type));
      }
    }
    return removeAccountInternal(account);
  }

  /** removeAccountInternal: the account goes from both databases; listeners and receivers are told. */
  private boolean removeAccountInternal(Account account) {
    Map<String, Integer> requesting;
    List<String> removedReceivers;
    synchronized (lock) {
      open();
      requesting = requestingPackages(account);
      removedReceivers = accountRemovedReceivers(account);
      boolean changed = de.delete("accounts", "name=? AND type=?", new String[] {account.name, account.type}) > 0;
      long ceId = findCeAccountId(account);
      if (ceId >= 0) ce.delete("accounts", "_id=?", new String[] {Long.toString(ceId)});
      if (!changed) return false;
      invalidateAccountsCaches();
      invalidateUserDataCaches();
    }
    for (Map.Entry<String, Integer> e : requesting.entrySet()) {
      if (isVisible(e.getValue())) notifyPackage(e.getKey());
    }
    sendAccountsChangedBroadcast();
    for (String p : removedReceivers) sendAccountRemovedBroadcast(account, p);
    return true;
  }

  @Override
  public void setPassword(Account account, String password) {
    int callingUid = Binder.getCallingUid();
    Objects.requireNonNull(account, "account cannot be null");
    setPasswordChecked(account, password, callingUid, "uid %s cannot set secrets for accounts of type: %s");
  }

  @Override
  public void clearPassword(Account account) {
    int callingUid = Binder.getCallingUid();
    Objects.requireNonNull(account, "account cannot be null");
    setPasswordChecked(account, null, callingUid, "uid %s cannot clear passwords for accounts of type: %s");
  }

  /** setPasswordInternal: a new password also drops the account's auth tokens. */
  private void setPasswordChecked(Account account, String password, int callingUid, String denial) {
    synchronized (lock) {
      if (!isAccountManagedByCaller(account.type, callingUid)) {
        throw new SecurityException(String.format(denial, callingUid, account.type));
      }
      if (password != null && password.length() > MAXIMUM_PASSWORD_LENGTH) return;
      open();
      long id = findDeAccountId(account);
      if (id < 0) return;
      ce.beginTransaction();
      try {
        ContentValues v = new ContentValues();
        v.put("password", password);
        ce.update("accounts", v, "_id=?", new String[] {Long.toString(id)});
        ce.delete("authtokens", "accounts_id=?", new String[] {Long.toString(id)});
        ce.setTransactionSuccessful();
      } finally {
        ce.endTransaction();
      }
      sendNotificationAccountUpdated(account);
    }
    sendAccountsChangedBroadcast();
  }

  @Override
  public void setUserData(Account account, String key, String value) {
    int callingUid = Binder.getCallingUid();
    if (key == null) throw new IllegalArgumentException("key is null");
    if (account == null) throw new IllegalArgumentException("account is null");
    synchronized (lock) {
      if (!isAccountManagedByCaller(account.type, callingUid)) {
        throw new SecurityException(
            String.format("uid %s cannot set user data for accounts of type: %s", callingUid, account.type));
      }
      open();
      long id = findDeAccountId(account);
      if (id < 0) return;
      if (value == null) {
        ce.delete("extras", "accounts_id=? AND key=?", new String[] {Long.toString(id), key});
      } else {
        ce.execSQL("INSERT OR REPLACE INTO extras (accounts_id, key, value) VALUES (?, ?, ?)",
            new Object[] {Long.valueOf(id), key, value});
      }
      invalidateUserDataCaches();
    }
  }

  @Override
  public void setAuthToken(Account account, String authTokenType, String authToken) {
    int callingUid = Binder.getCallingUid();
    Objects.requireNonNull(account, "account cannot be null");
    Objects.requireNonNull(authTokenType, "authTokenType cannot be null");
    synchronized (lock) {
      if (!isAccountManagedByCaller(account.type, callingUid)) {
        throw new SecurityException(String.format(
            "uid %s cannot set auth tokens associated with accounts of type: %s", callingUid, account.type));
      }
      open();
      long id = findCeAccountId(account);
      if (id < 0) return;
      // saveAuthTokenToDatabase: replace the token of that type.
      ce.beginTransaction();
      try {
        ce.delete("authtokens", "accounts_id=? AND type=?", new String[] {Long.toString(id), authTokenType});
        ContentValues v = new ContentValues();
        v.put("accounts_id", Long.valueOf(id));
        v.put("type", authTokenType);
        v.put("authtoken", authToken);
        ce.insert("authtokens", "authtoken", v);
        ce.setTransactionSuccessful();
      } finally {
        ce.endTransaction();
      }
    }
  }

  @Override
  public void invalidateAuthToken(String accountType, String authToken) {
    Objects.requireNonNull(accountType, "accountType cannot be null");
    Objects.requireNonNull(authToken, "authToken cannot be null");
    synchronized (lock) {
      open();
      // AccountsDb.invalidateAuthToken: every token of that value for accounts of that type.
      ce.execSQL("DELETE FROM authtokens WHERE authtoken=? AND accounts_id IN (SELECT _id FROM accounts WHERE type=?)",
          new Object[] {authToken, accountType});
    }
  }

  @Override
  public boolean setAccountVisibility(Account account, String packageName, int newVisibility) {
    Objects.requireNonNull(account, "account cannot be null");
    Objects.requireNonNull(packageName, "packageName cannot be null");
    int callingUid = Binder.getCallingUid();
    synchronized (lock) {
      if (!isAccountManagedByCaller(account.type, callingUid) && !isSystem(callingUid)) {
        throw new SecurityException(
            String.format("uid %s cannot get secrets for accounts of type: %s", callingUid, account.type));
      }
      open();
      return setVisibilityLocked(account, packageName, newVisibility, true, callingUid);
    }
  }

  private boolean isSpecialPackageKey(String packageName) {
    return KEY_LEGACY_VISIBLE.equals(packageName) || KEY_LEGACY_NOT_VISIBLE.equals(packageName);
  }

  /** The private setAccountVisibility of AccountManagerService (called under the lock). */
  private boolean setVisibilityLocked(Account account, String packageName, int newVisibility, boolean notify,
      int callingUid) {
    Map<String, Integer> packagesToVisibility = new HashMap<>();
    List<String> removedReceivers = new ArrayList<>();
    if (notify) {
      if (isSpecialPackageKey(packageName)) {
        packagesToVisibility = requestingPackages(account);
        removedReceivers = accountRemovedReceivers(account);
      } else {
        if (!canCallerAccessPackage(packageName)) return false;
        packagesToVisibility.put(packageName, resolveAccountVisibility(account, packageName));
        if (isVisible(resolveAccountVisibility(account, packageName)) && accountRemovedReceivers(account).contains(packageName)) {
          removedReceivers.add(packageName);
        }
      }
      Integer old = storedVisibility(account).get(packageName);
      if (old != null && old == newVisibility) notify = false;
    } else if (!isSpecialPackageKey(packageName) && !canCallerAccessPackage(packageName)) {
      return false;
    }
    long id = findDeAccountId(account);
    if (id < 0) return false;
    de.execSQL("INSERT OR REPLACE INTO visibility (accounts_id, _package, value) VALUES (?, ?, ?)",
        new Object[] {Long.valueOf(id), packageName, Long.valueOf(newVisibility)});
    invalidateAccountsCaches();
    if (notify) {
      for (Map.Entry<String, Integer> e : packagesToVisibility.entrySet()) {
        // As in AOSP, the current visibility is resolved for packageName, not for the entry.
        if (isVisible(e.getValue()) != isVisible(resolveAccountVisibility(account, packageName))) {
          notifyPackage(e.getKey());
        }
      }
      for (String p : removedReceivers) {
        if (!isVisible(resolveAccountVisibility(account, p))) sendAccountRemovedBroadcast(account, p);
      }
      sendAccountsChangedBroadcast();
    }
    return true;
  }

  @Override
  public boolean accountAuthenticated(Account account) {
    int callingUid = Binder.getCallingUid();
    Objects.requireNonNull(account, "account cannot be null");
    synchronized (lock) {
      if (!isAccountManagedByCaller(account.type, callingUid)) {
        throw new SecurityException(String.format(
            "uid %s cannot notify authentication for accounts of type: %s", callingUid, account.type));
      }
      open();
      ContentValues v = new ContentValues();
      v.put("last_password_entry_time_millis_epoch", Long.valueOf(System.currentTimeMillis()));
      return de.update("accounts", v, "name=? AND type=?", new String[] {account.name, account.type}) > 0;
    }
  }

  @Override
  public void registerAccountListener(String[] accountTypes, String opPackageName) {
    synchronized (receiversForType) {
      for (String type : accountTypes == null ? new String[] {null} : accountTypes) {
        receiversForType.computeIfAbsent(type, t -> new HashMap<>()).merge(opPackageName, 1, Integer::sum);
      }
    }
  }

  @Override
  public void unregisterAccountListener(String[] accountTypes, String opPackageName) {
    synchronized (receiversForType) {
      for (String type : accountTypes == null ? new String[] {null} : accountTypes) {
        Map<String, Integer> receivers = receiversForType.get(type);
        if (receivers == null || receivers.get(opPackageName) == null) {
          throw new IllegalArgumentException("attempt to unregister wrong receiver");
        }
        int count = receivers.get(opPackageName);
        if (count == 1) {
          receivers.remove(opPackageName);
        } else {
          receivers.put(opPackageName, count - 1);
        }
      }
    }
  }

  // --- IAccountManager: sessions with the authenticator ------------------------------------

  private static final String KEY_INTENT = "intent";
  private static final String KEY_AUTHTOKEN = "authtoken";
  private static final String KEY_BOOLEAN_RESULT = "booleanResult";
  private static final String KEY_ERROR_CODE = "errorCode";
  private static final String KEY_ERROR_MESSAGE = "errorMessage";
  private static final String KEY_ANDROID_PACKAGE_NAME = "androidPackageName";
  private static final String KEY_CALLER_UID = "callerUid";
  private static final String KEY_CALLER_PID = "callerPid";
  private static final String KEY_NOTIFY_ON_FAILURE = "notifyOnAuthFailure";
  private static final String KEY_AUTH_TOKEN_LABEL = "authTokenLabelKey";
  private static final int ERROR_CODE_INVALID_RESPONSE = 5;
  private static final int ERROR_CODE_BAD_ARGUMENTS = 7;
  private static final long BIND_AUTO_CREATE = 0x1;

  /** How many calls of a session to an authenticator this thread is in. */
  private static final ThreadLocal<int[]> AUTHENTICATOR_CALLS = ThreadLocal.withInitial(() -> new int[1]);

  /**
   * Whether this thread is in a call of system_server to an account authenticator: the
   * authenticator's Transport then checks ACCOUNT_MANAGER for its caller, which on a phone is
   * system_server (uid 1000), not the application whose process runs it.
   */
  static boolean isCallingAuthenticator() {
    return AUTHENTICATOR_CALLS.get()[0] > 0;
  }

  /**
   * Runs `call` on this thread as part of such a call when `authenticatorCall` is set: a
   * transaction to a service of another process (ProcessBinder) carries its caller with it.
   */
  static void asAuthenticatorCaller(boolean authenticatorCall, Runnable call) {
    if (!authenticatorCall) {
      call.run();
      return;
    }
    int[] depth = AUTHENTICATOR_CALLS.get();
    depth[0]++;
    try {
      call.run();
    } finally {
      depth[0]--;
    }
  }

  /**
   * AccountManagerService.Session: binds to the authenticator of the account type, runs the
   * operation once connected, and hands the authenticator's answer to the caller's response.
   */
  private abstract class Session extends android.accounts.IAccountAuthenticatorResponse.Stub {
    final String accountType;
    final boolean expectActivityLaunch;
    final boolean stripAuthTokenFromResult;
    IAccountManagerResponse response;
    android.accounts.IAccountAuthenticator authenticator;
    private final android.app.IServiceConnection.Stub connection = new android.app.IServiceConnection.Stub() {
      @Override
      public void connected(android.content.ComponentName name, android.os.IBinder service,
          android.app.IBinderSession session, boolean dead) {
        if (dead || service == null) {
          // onServiceDisconnected while the session is open.
          authenticator = null;
          IAccountManagerResponse r = getResponseAndClose();
          if (r != null) {
            try {
              r.onError(ERROR_CODE_REMOTE_EXCEPTION, "disconnected");
            } catch (android.os.RemoteException e) {
              // nobody to tell
            }
          }
          return;
        }
        authenticator = android.accounts.IAccountAuthenticator.Stub.asInterface(service);
        // The call comes from system_server, which holds ACCOUNT_MANAGER (see
        // isCallingAuthenticator); what the authenticator calls back keeps the application's uid.
        int[] depth = AUTHENTICATOR_CALLS.get();
        depth[0]++;
        try {
          run();
        } catch (android.os.RemoteException e) {
          onError(ERROR_CODE_REMOTE_EXCEPTION, "remote exception");
        } finally {
          depth[0]--;
        }
      }
    };
    private boolean bound;

    Session(IAccountManagerResponse response, String accountType, boolean expectActivityLaunch,
        boolean stripAuthTokenFromResult) {
      if (accountType == null) throw new IllegalArgumentException("accountType is null");
      this.response = response;
      this.accountType = accountType;
      this.expectActivityLaunch = expectActivityLaunch;
      this.stripAuthTokenFromResult = stripAuthTokenFromResult;
    }

    abstract void run() throws android.os.RemoteException;

    /** Session.bind and bindToAuthenticator. */
    void bind() {
      android.content.ComponentName component;
      synchronized (lock) {
        component = authenticatorFor(accountType) == null ? null : authenticatorComponents.get(accountType);
      }
      if (component != null) {
        Intent intent = new Intent(ACTION_AUTHENTICATOR_INTENT);
        intent.setComponent(component);
        // Before the call: the answer may come before bindService returns, and it unbinds.
        synchronized (this) {
          bound = true;
        }
        if (activity.activeServices().bindService(intent, null, connection, BIND_AUTO_CREATE) != 0) return;
        synchronized (this) {
          bound = false;
        }
        System.err.println("W/AccountManagerService: bindService to " + component + " failed");
      }
      onError(ERROR_CODE_REMOTE_EXCEPTION, "bind failure");
    }

    /** getResponseAndClose: the response, once; the authenticator is unbound. */
    IAccountManagerResponse getResponseAndClose() {
      IAccountManagerResponse r;
      boolean unbind;
      synchronized (this) {
        r = response;
        if (r == null) return null;
        response = null;
        unbind = bound;
        bound = false;
      }
      if (unbind) activity.activeServices().unbindService(connection);
      authenticator = null;
      return r;
    }

    /** checkKeyIntent: an intent handed out must open an activity of the authenticator's package. */
    boolean checkKeyIntent(Bundle result) {
      Object intent = result == null ? null : Reflect.call(result, "getParcelable", KEY_INTENT);
      if (intent == null) return true;
      if (!(intent instanceof Intent)) return false;
      android.content.pm.ResolveInfo ri = packages.resolveIntent((Intent) intent, null, 0, 0);
      AuthenticatorDescription d;
      synchronized (lock) {
        d = authenticatorFor(accountType);
      }
      return ri != null && d != null && d.packageName.equals(ri.activityInfo.applicationInfo.packageName);
    }

    @Override
    public void onResult(Bundle result) {
      Bundle.setDefusable(result, true);
      if (result != null && !checkKeyIntent(result)) {
        onError(ERROR_CODE_INVALID_RESPONSE, "invalid intent in bundle returned");
        return;
      }
      IAccountManagerResponse r = expectActivityLaunch && result != null && result.containsKey(KEY_INTENT)
          ? response : getResponseAndClose();
      if (r == null) return;
      try {
        if (result == null) {
          r.onError(ERROR_CODE_INVALID_RESPONSE, "null bundle returned");
        } else {
          if (stripAuthTokenFromResult) result.remove(KEY_AUTHTOKEN);
          if (result.getInt(KEY_ERROR_CODE, -1) > 0) {
            r.onError(result.getInt(KEY_ERROR_CODE, -1), result.getString(KEY_ERROR_MESSAGE));
          } else {
            r.onResult(result);
          }
        }
      } catch (android.os.RemoteException e) {
        // the caller is gone
      }
    }

    @Override
    public void onRequestContinued() {}

    @Override
    public void onError(int errorCode, String errorMessage) {
      IAccountManagerResponse r = getResponseAndClose();
      if (r == null) return;
      try {
        r.onError(errorCode, errorMessage);
      } catch (android.os.RemoteException e) {
        // the caller is gone
      }
    }
  }

  private static void requireResponse(IAccountManagerResponse response) {
    if (response == null) throw new IllegalArgumentException("response is null");
  }

  /** The caller's package, for the options AccountManagerService adds (KEY_ANDROID_PACKAGE_NAME). */
  private Bundle callerOptions(Bundle options) {
    Bundle out = options != null ? options : new Bundle();
    Bundle.setDefusable(out, true);
    out.putInt(KEY_CALLER_UID, Binder.getCallingUid());
    out.putInt(KEY_CALLER_PID, Binder.getCallingPid());
    return out;
  }

  @Override
  public void addAccount(IAccountManagerResponse response, String accountType, String authTokenType,
      String[] requiredFeatures, boolean expectActivityLaunch, Bundle options) {
    addAccountAsUser(response, accountType, authTokenType, requiredFeatures, expectActivityLaunch, options, 0);
  }

  @Override
  public void addAccountAsUser(IAccountManagerResponse response, String accountType, String authTokenType,
      String[] requiredFeatures, boolean expectActivityLaunch, Bundle options, int userId) {
    requireResponse(response);
    if (accountType == null) throw new IllegalArgumentException("accountType is null");
    if (userId != 0 && !isSystem(Binder.getCallingUid())) {
      throw new SecurityException(String.format("User %s trying to add account for %s", 0, userId));
    }
    final Bundle opts = callerOptions(options);
    new Session(response, accountType, expectActivityLaunch, true) {
      @Override
      void run() throws android.os.RemoteException {
        authenticator.addAccount(this, accountType, authTokenType, requiredFeatures, opts);
      }
    }.bind();
  }

  /**
   * getAuthToken: a token already saved is answered at once; otherwise the authenticator is
   * asked and the token it gives is saved (saveAuthTokenToDatabase), unless it keeps custom
   * tokens. Only the authenticator's own package is granted tokens here
   * (GrantCredentialsPermissionActivity, the system screen for the others, is not available).
   */
  @Override
  public void getAuthToken(IAccountManagerResponse response, Account account, String authTokenType,
      boolean notifyOnAuthFailure, boolean expectActivityLaunch, Bundle loginOptions) {
    Bundle.setDefusable(loginOptions, true);
    requireResponse(response);
    try {
      if (account == null) {
        response.onError(ERROR_CODE_BAD_ARGUMENTS, "account is null");
        return;
      }
      if (authTokenType == null) {
        response.onError(ERROR_CODE_BAD_ARGUMENTS, "authTokenType is null");
        return;
      }
    } catch (android.os.RemoteException e) {
      return;
    }
    int callerUid = Binder.getCallingUid();
    AuthenticatorDescription d;
    synchronized (lock) {
      d = authenticatorFor(account.type);
    }
    final boolean customTokens = d != null && Boolean.TRUE.equals(Reflect.get(d, "customTokens"));
    String callerPkg = loginOptions == null ? null : loginOptions.getString(KEY_ANDROID_PACKAGE_NAME);
    String[] owned = packages.getPackagesForUid(callerUid);
    if (callerPkg == null || owned == null || !Arrays.asList(owned).contains(callerPkg)) {
      throw new SecurityException(
          String.format("Uid %s is attempting to illegally masquerade as package %s!", callerUid, callerPkg));
    }
    final boolean permissionGranted = customTokens || isSystem(callerUid)
        || (d != null && d.packageName.equals(callerPkg));
    final Bundle opts = callerOptions(loginOptions);
    if (notifyOnAuthFailure) opts.putBoolean(KEY_NOTIFY_ON_FAILURE, true);
    if (!customTokens && permissionGranted) {
      String saved;
      synchronized (lock) {
        open();
        long id = findCeAccountId(account);
        saved = id < 0 ? null
            : queryString(ce, "SELECT authtoken FROM authtokens WHERE accounts_id=? AND type=?", Long.toString(id),
                authTokenType);
      }
      if (saved != null) {
        Bundle result = new Bundle();
        result.putString(KEY_AUTHTOKEN, saved);
        result.putString(KEY_ACCOUNT_NAME, account.name);
        result.putString(KEY_ACCOUNT_TYPE, account.type);
        try {
          response.onResult(result);
        } catch (android.os.RemoteException e) {
          // the caller is gone
        }
        return;
      }
    }
    new Session(response, account.type, expectActivityLaunch, false) {
      @Override
      void run() throws android.os.RemoteException {
        if (!permissionGranted) {
          authenticator.getAuthTokenLabel(this, authTokenType);
        } else {
          authenticator.getAuthToken(this, account, authTokenType, opts);
        }
      }

      @Override
      public void onResult(Bundle result) {
        Bundle.setDefusable(result, true);
        if (result != null) {
          if (result.containsKey(KEY_AUTH_TOKEN_LABEL)) {
            onError(ERROR_CODE_UNSUPPORTED_OPERATION, "[AnyAndroid] GrantCredentialsPermissionActivity indisponible");
            return;
          }
          String authToken = result.getString(KEY_AUTHTOKEN);
          if (authToken != null) {
            String name = result.getString(KEY_ACCOUNT_NAME);
            String type = result.getString(KEY_ACCOUNT_TYPE);
            if (name == null || name.isEmpty() || type == null || type.isEmpty()) {
              onError(ERROR_CODE_INVALID_RESPONSE, "the type and name should not be empty");
              return;
            }
            if (!type.equals(accountType)) {
              onError(ERROR_CODE_INVALID_RESPONSE, "incorrect account type");
              return;
            }
            if (!customTokens) saveAuthToken(new Account(name, type), authTokenType, authToken);
          }
        }
        super.onResult(result);
      }
    }.bind();
  }

  /** saveAuthTokenToDatabase, from a session (the authenticator answered). */
  private void saveAuthToken(Account account, String authTokenType, String authToken) {
    synchronized (lock) {
      open();
      long id = findCeAccountId(account);
      if (id < 0) return;
      ce.beginTransaction();
      try {
        ce.delete("authtokens", "accounts_id=? AND type=?", new String[] {Long.toString(id), authTokenType});
        ContentValues v = new ContentValues();
        v.put("accounts_id", Long.valueOf(id));
        v.put("type", authTokenType);
        v.put("authtoken", authToken);
        ce.insert("authtokens", "authtoken", v);
        ce.setTransactionSuccessful();
      } finally {
        ce.endTransaction();
      }
    }
  }

  /** removeAccountAsUser: the authenticator says whether removal is allowed (RemoveAccountSession). */
  @Override
  public void removeAccountAsUser(IAccountManagerResponse response, Account account, boolean expectActivityLaunch,
      int userId) {
    if (account == null) throw new IllegalArgumentException("account cannot be null");
    if (response == null) throw new IllegalArgumentException("response cannot be null");
    int callingUid = Binder.getCallingUid();
    synchronized (lock) {
      if (!isAccountManagedByCaller(account.type, callingUid) && !isSystem(callingUid)) {
        throw new SecurityException(
            String.format("uid %s cannot remove accounts of type: %s", callingUid, account.type));
      }
    }
    new Session(response, account.type, expectActivityLaunch, true) {
      @Override
      void run() throws android.os.RemoteException {
        authenticator.getAccountRemovalAllowed(this, account);
      }

      @Override
      public void onResult(Bundle result) {
        Bundle.setDefusable(result, true);
        if (result != null && result.containsKey(KEY_BOOLEAN_RESULT) && !result.containsKey(KEY_INTENT)
            && result.getBoolean(KEY_BOOLEAN_RESULT, false)) {
          removeAccountInternal(account);
        }
        super.onResult(result);
      }
    }.bind();
  }

  @Override
  public void hasFeatures(IAccountManagerResponse response, Account account, String[] features, int userId,
      String opPackageName) {
    requireResponse(response);
    if (account == null) throw new IllegalArgumentException("account is null");
    if (features == null) throw new IllegalArgumentException("features is null");
    new Session(response, account.type, false, true) {
      @Override
      void run() throws android.os.RemoteException {
        authenticator.hasFeatures(this, account, features);
      }
    }.bind();
  }

  @Override
  public void updateCredentials(IAccountManagerResponse response, Account account, String authTokenType,
      boolean expectActivityLaunch, Bundle options) {
    requireResponse(response);
    if (account == null) throw new IllegalArgumentException("account is null");
    final Bundle opts = callerOptions(options);
    new Session(response, account.type, expectActivityLaunch, true) {
      @Override
      void run() throws android.os.RemoteException {
        authenticator.updateCredentials(this, account, authTokenType, opts);
      }
    }.bind();
  }

  @Override
  public void editProperties(IAccountManagerResponse response, String accountType, boolean expectActivityLaunch) {
    requireResponse(response);
    if (accountType == null) throw new IllegalArgumentException("accountType is null");
    int callingUid = Binder.getCallingUid();
    synchronized (lock) {
      if (!isAccountManagedByCaller(accountType, callingUid) && !isSystem(callingUid)) {
        throw new SecurityException(String.format("uid %s cannot edit authenticator properites for account type: %s",
            callingUid, accountType));
      }
    }
    new Session(response, accountType, expectActivityLaunch, true) {
      @Override
      void run() throws android.os.RemoteException {
        authenticator.editProperties(this, accountType);
      }
    }.bind();
  }

  @Override
  public void confirmCredentialsAsUser(IAccountManagerResponse response, Account account, Bundle options,
      boolean expectActivityLaunch, int userId) {
    requireResponse(response);
    if (account == null) throw new IllegalArgumentException("account is null");
    final Bundle opts = callerOptions(options);
    new Session(response, account.type, expectActivityLaunch, true) {
      @Override
      void run() throws android.os.RemoteException {
        authenticator.confirmCredentials(this, account, opts);
      }

      @Override
      public void onResult(Bundle result) {
        // updateLastAuthenticatedTime on a successful confirmation.
        if (result != null && result.getBoolean(KEY_BOOLEAN_RESULT, false)) {
          synchronized (lock) {
            open();
            ContentValues v = new ContentValues();
            v.put("last_password_entry_time_millis_epoch", Long.valueOf(System.currentTimeMillis()));
            de.update("accounts", v, "name=? AND type=?", new String[] {account.name, account.type});
          }
        }
        super.onResult(result);
      }
    }.bind();
  }

  @Override
  public void getAuthTokenLabel(IAccountManagerResponse response, String accountType, String authTokenType) {
    if (accountType == null) throw new IllegalArgumentException("accountType is null");
    if (authTokenType == null) throw new IllegalArgumentException("authTokenType is null");
    if (!isSystem(Binder.getCallingUid())) throw new SecurityException("can only call from system");
    new Session(response, accountType, false, false) {
      @Override
      void run() throws android.os.RemoteException {
        authenticator.getAuthTokenLabel(this, authTokenType);
      }
    }.bind();
  }

  /** The session bundles of AOSP are encrypted by the system; not ported: "bind failure" is not honest here. */
  @Override
  public void startAddAccountSession(IAccountManagerResponse response, String accountType, String authTokenType,
      String[] requiredFeatures, boolean expectActivityLaunch, Bundle options) {
    requireResponse(response);
    if (accountType == null) throw new IllegalArgumentException("accountType is null");
    unsupported(response, "startAddAccountSession");
  }

  @Override
  public void startUpdateCredentialsSession(IAccountManagerResponse response, Account account, String authTokenType,
      boolean expectActivityLaunch, Bundle options) {
    requireResponse(response);
    if (account == null) throw new IllegalArgumentException("account is null");
    unsupported(response, "startUpdateCredentialsSession");
  }

  @Override
  public void isCredentialsUpdateSuggested(IAccountManagerResponse response, Account account, String statusToken) {
    requireResponse(response);
    if (account == null) throw new IllegalArgumentException("account is null");
    if (statusToken == null || statusToken.isEmpty()) throw new IllegalArgumentException("status token is empty");
    new Session(response, account.type, false, false) {
      @Override
      void run() throws android.os.RemoteException {
        authenticator.isCredentialsUpdateSuggested(this, account, statusToken);
      }
    }.bind();
  }

  private static void unsupported(IAccountManagerResponse response, String what) {
    try {
      response.onError(ERROR_CODE_UNSUPPORTED_OPERATION, "[AnyAndroid] " + what + " non porté (paquets de session chiffrés)");
    } catch (android.os.RemoteException e) {
      // the caller is gone
    }
  }

  /**
   * GetAccountsByTypeAndFeatureSession: the authenticator is asked, account by account
   * (hasFeatures), whether each visible account of the type has the features; those it confirms
   * are delivered once all are checked (no account: at once, the authenticator bound all the
   * same, as AccountManagerService does).
   */
  private class FeatureSession extends Session {
    private final String[] features;
    private final String packageName;
    private final boolean includeManagedNotVisible;
    private Account[] ofType;
    private final java.util.List<Account> withFeatures = new java.util.ArrayList<>();
    private int current;

    FeatureSession(IAccountManagerResponse response, String accountType, String[] features, String packageName,
        boolean includeManagedNotVisible) {
      super(response, accountType, false, true);
      this.features = features;
      this.packageName = packageName;
      this.includeManagedNotVisible = includeManagedNotVisible;
    }

    @Override
    void run() throws android.os.RemoteException {
      ofType = accountsAsUserForPackage(accountType, 0, packageName, includeManagedNotVisible);
      current = 0;
      checkAccount();
    }

    private void checkAccount() {
      if (current >= ofType.length) {
        IAccountManagerResponse r = getResponseAndClose();
        if (r != null) deliver(r, withFeatures.toArray(new Account[0]));
        return;
      }
      android.accounts.IAccountAuthenticator a = authenticator;
      if (a == null) return;  // the session was closed meanwhile
      try {
        a.hasFeatures(this, ofType[current], features);
      } catch (android.os.RemoteException e) {
        onError(ERROR_CODE_REMOTE_EXCEPTION, "remote exception");
      }
    }

    @Override
    public void onResult(Bundle result) {
      Bundle.setDefusable(result, true);
      if (result == null) {
        onError(ERROR_CODE_INVALID_RESPONSE, "null bundle");
        return;
      }
      if (result.getBoolean(KEY_BOOLEAN_RESULT, false)) withFeatures.add(ofType[current]);
      current++;
      checkAccount();
    }

    /** sendResult: the accounts found, in KEY_ACCOUNTS. */
    void deliver(IAccountManagerResponse r, Account[] found) {
      Bundle result = new Bundle();
      Reflect.call(result, "putParcelableArray", "accounts", found);
      try {
        r.onResult(result);
      } catch (android.os.RemoteException e) {
        // the caller is gone
      }
    }
  }

  /**
   * getAccountsByFeatures without features needs no authenticator: the visible accounts of the
   * type, in KEY_ACCOUNTS. With features, the authenticator checks each one (FeatureSession).
   */
  @Override
  public void getAccountsByFeatures(IAccountManagerResponse response, String accountType, String[] features,
      String opPackageName) {
    if (response == null) throw new IllegalArgumentException("response is null");
    if (accountType == null) throw new IllegalArgumentException("accountType is null");
    if (features != null && features.length > 0) {
      new FeatureSession(response, accountType, features, opPackageName, false).bind();
      return;
    }
    Account[] accounts = accountsAsUserForPackage(accountType, 0, opPackageName, false);
    Bundle result = new Bundle();
    Reflect.call(result, "putParcelableArray", "accounts", accounts);
    try {
      response.onResult(result);
    } catch (android.os.RemoteException e) {
      // the caller is gone
    }
  }

  /**
   * getAccountByTypeAndFeatures without features: no account gives an empty bundle, one account
   * its name and type (handleGetAccountsResult). Several accounts, or one the user must allow,
   * need ChooseAccountActivity, which the host cannot start: the answer says so
   * (ERROR_CODE_UNSUPPORTED_OPERATION). With features, the authenticator first keeps those
   * that have them (FeatureSession), then the same rule applies.
   */
  @Override
  public void getAccountByTypeAndFeatures(IAccountManagerResponse response, String accountType, String[] features,
      String opPackageName) {
    if (response == null) throw new IllegalArgumentException("response is null");
    if (accountType == null) throw new IllegalArgumentException("accountType is null");
    if (features != null && features.length > 0) {
      new FeatureSession(response, accountType, features, opPackageName, true) {
        @Override
        void deliver(IAccountManagerResponse r, Account[] found) {
          handleGetAccountsResult(r, found, opPackageName);
        }
      }.bind();
      return;
    }
    handleGetAccountsResult(response, accountsAsUserForPackage(accountType, 0, opPackageName, true), opPackageName);
  }

  /** handleGetAccountsResult: none, one account (its name and type), or the chooser. */
  private void handleGetAccountsResult(IAccountManagerResponse response, Account[] accounts, String opPackageName) {
    try {
      boolean chooser = accounts.length > 1;
      if (accounts.length == 1) {
        synchronized (lock) {
          chooser = resolveAccountVisibility(accounts[0], opPackageName) == VISIBILITY_USER_MANAGED_NOT_VISIBLE;
        }
      }
      if (chooser) {
        response.onError(ERROR_CODE_UNSUPPORTED_OPERATION, "[AnyAndroid] ChooseAccountActivity indisponible");
        return;
      }
      Bundle result = new Bundle();
      if (accounts.length == 1) {
        result.putString(KEY_ACCOUNT_NAME, accounts[0].name);
        result.putString(KEY_ACCOUNT_TYPE, accounts[0].type);
      }
      response.onResult(result);
    } catch (android.os.RemoteException e) {
      // the caller is gone
    }
  }
}
