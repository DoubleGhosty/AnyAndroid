package aa.host.services;

import android.os.Binder;
import android.os.Bundle;
import android.view.textservice.SpellCheckerInfo;
import android.view.textservice.SpellCheckerSubtype;
import com.android.internal.textservice.ISpellCheckerSessionListener;
import com.android.internal.textservice.ITextServicesManager;
import com.android.internal.textservice.ITextServicesSessionListener;

/**
 * The "textservices" service: TextServicesManagerService (android-17.0.0_r1) on a device without spell checker. Spell
 * checking is on (Settings.Secure.SPELL_CHECKER_ENABLED by default) and no application does it, so the text fields open
 * no session. The applications that could (android.service.textservice.SpellCheckerService), such as the system image's
 * LatinIME, are not looked for.
 */
public final class TextServicesService extends ITextServicesManager.Stub {
  private final PackageService packages;

  public TextServicesService(PackageService packages) {
    this.packages = packages;
  }

  private void verifyUser(int userId) {
    if (userId != 0 && packages.checkUidPermission("android.permission.INTERACT_ACROSS_USERS_FULL", Binder.getCallingUid()) != 0) {
      throw new SecurityException("Cross-user interaction requires INTERACT_ACROSS_USERS_FULL. userId=" + userId
          + " callingUserId=0");
    }
  }

  public SpellCheckerInfo getCurrentSpellChecker(int userId, String locale) {
    verifyUser(userId);
    return null;
  }

  public SpellCheckerSubtype getCurrentSpellCheckerSubtype(int userId, boolean allowImplicitlySelectedSubtype) {
    verifyUser(userId);
    return null;
  }

  public SpellCheckerInfo[] getEnabledSpellCheckers(int userId) {
    verifyUser(userId);
    return null;  // and not an empty array
  }

  public boolean isSpellCheckerEnabled(int userId) {
    verifyUser(userId);
    return true;
  }

  /** No checker has the asked identifier. */
  public void getSpellCheckerService(int userId, String sciId, String locale, ITextServicesSessionListener tsListener,
      ISpellCheckerSessionListener scListener, Bundle bundle, int supportedAttributes) {
    verifyUser(userId);
  }

  public void finishSpellCheckerService(int userId, ISpellCheckerSessionListener listener) {
    verifyUser(userId);
  }
}
