package aa.host.services;

/**
 * The "grammatical_inflection" service (GrammaticalInflectionService, Android 14): the
 * grammatical gender the user chose for the system's language. None was chosen here
 * (GRAMMATICAL_GENDER_NOT_SPECIFIED). Reading it takes READ_SYSTEM_GRAMMATICAL_GENDER, as on a
 * phone; peeking at it (Configuration, for the system) does not. Changing it is the Settings
 * application's business and is not done here.
 */
public final class GrammaticalInflectionService extends android.app.IGrammaticalInflectionManager.Stub {
  /** Configuration.GRAMMATICAL_GENDER_NOT_SPECIFIED. */
  private static final int NOT_SPECIFIED = 0;
  private final PackageService packages;

  public GrammaticalInflectionService(PackageService packages) {
    this.packages = packages;
  }

  public int getSystemGrammaticalGender(android.content.AttributionSource source, int userId) {
    int uid = android.os.Binder.getCallingUid();
    if (uid != 1000 && uid != 0
        && packages.checkUidPermission("android.permission.READ_SYSTEM_GRAMMATICAL_GENDER", uid) != 0) {
      throw new SecurityException("AttributionSource: " + source + " does not have READ_SYSTEM_GRAMMATICAL_GENDER permission.");
    }
    return NOT_SPECIFIED;
  }

  public int peekSystemGrammaticalGenderByUserId(android.content.AttributionSource source, int userId) {
    return NOT_SPECIFIED;
  }
}
