package aa.host;

import android.app.Activity;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.hardware.biometrics.BiometricPrompt;
import android.os.CancellationSignal;
import android.os.SystemClock;
import android.security.keystore.KeyGenParameterSpec;
import java.security.KeyStore;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.TimeUnit;
import javax.crypto.Cipher;
import javax.crypto.KeyGenerator;
import javax.crypto.SecretKey;

/**
 * BiometricPrompt and the screen lock credential in an application (e2e process-hello*), by the answers AA_HOST_HELLO makes up:
 * what the device says it has, each end of a request, two at once, an application that goes behind or dies, the activity of
 * KeyguardManager, keys that ask for the person, FingerprintManager. Each step says how many answers it takes.
 */
public final class HelloProbe {
  private static final int STRONG = 0xf, WEAK = 0xff, CREDENTIAL = 0x8000, IDENTITY_CHECK = 0x10000;
  /** KeyProperties.AUTH_DEVICE_CREDENTIAL, AUTH_BIOMETRIC_STRONG. */
  private static final int AUTH_DEVICE_CREDENTIAL = 1, AUTH_BIOMETRIC_STRONG = 2;
  private static final long LONGEST_MS = 60_000;

  private static final CompletableFuture<Activity> activity = new CompletableFuture<>();
  private static CompletableFuture<Integer> answer;

  private HelloProbe() {}

  private interface Check {
    void run(Context app, Activity front) throws Exception;
  }

  private static Object start(Object app, Check check) {
    new Thread(() -> {
      try {
        check.run((Context) app, activity.get(LONGEST_MS, TimeUnit.MILLISECONDS));
      } catch (Throwable t) {
        say("échec " + t);
        t.printStackTrace();
      }
      ProcessLauncher.endFromProbe();
    }, "sonde").start();
    return Boolean.FALSE;
  }

  /** From samples/hello-demo. */
  public static void created(Activity a) {
    activity.complete(a);
  }

  public static void answered(int result) {
    answer.complete(result);
  }

  private static void say(String line) {
    System.out.println("hello : " + line);
  }

  // --- A request -------------------------------------------------------------------------------------------------

  private static final class Request extends BiometricPrompt.AuthenticationCallback {
    final CancellationSignal cancel = new CancellationSignal();
    private final CompletableFuture<String> end = new CompletableFuture<>();
    private String failures = "";

    Request(Context context, BiometricPrompt prompt, BiometricPrompt.CryptoObject crypto) {
      if (crypto == null) {
        prompt.authenticate(cancel, context.getMainExecutor(), this);
      } else {
        prompt.authenticate(crypto, cancel, context.getMainExecutor(), this);
      }
    }

    @Override
    public void onAuthenticationFailed() {
      failures += "échec, ";
    }

    @Override
    public void onAuthenticationError(int code, CharSequence text) {
      end.complete(failures + "erreur " + code);
    }

    @Override
    public void onAuthenticationSucceeded(BiometricPrompt.AuthenticationResult result) {
      end.complete(failures + "réussi, type " + result.getAuthenticationType()
          + (result.getCryptoObject() == null ? "" : ", avec l'objet"));
    }

    String end() throws Exception {
      return end.get(LONGEST_MS, TimeUnit.MILLISECONDS);
    }
  }

  private static BiometricPrompt prompt(Context context, int authenticators, String title) {
    BiometricPrompt.Builder b = new BiometricPrompt.Builder(context).setTitle(title).setSubtitle("Sous-titre")
        .setDescription("Description").setAllowedAuthenticators(authenticators);
    if ((authenticators & CREDENTIAL) == 0) b.setNegativeButton("Annuler", context.getMainExecutor(), (d, which) -> {});
    return b.build();
  }

  private static Request ask(Context context, String title) {
    return new Request(context, prompt(context, WEAK | CREDENTIAL, title), null);
  }

  /** From DyingService, in its own process. */
  public static void askAndDie(Context service) {
    ask(service, "Mourant");
    new Thread(() -> {
      SystemClock.sleep(1000);
      android.os.Process.killProcess(android.os.Process.myPid());
    }).start();
  }

  // --- The steps ------------------------------------------------------------------------------------------------

  private static String attempt(java.util.concurrent.Callable<?> what) {
    try {
      return String.valueOf(what.call());
    } catch (Throwable t) {
      return cause(t);
    }
  }

  private static String cause(Throwable t) {
    StringBuilder out = new StringBuilder(t.getClass().getSimpleName());
    for (Throwable c = t.getCause(); c != null; c = c.getCause()) out.append(" < ").append(c.getClass().getSimpleName());
    return out.toString();
  }

  /** What an application asks before it asks for anyone. */
  private static void device(Context app, Activity front) {
    Object biometrics = Reflect.call(app, "getSystemService", "biometric");
    int[] asked = {STRONG, WEAK, CREDENTIAL, STRONG | CREDENTIAL, WEAK | CREDENTIAL, IDENTITY_CHECK, 0, 1, 0x7fff};
    for (int a : asked) say("peut-on, " + Integer.toHexString(a) + " : " + attempt(() -> Reflect.call(biometrics, "canAuthenticate", a)));
    say("dernière fois : " + attempt(() -> Reflect.call(biometrics, "getLastAuthenticationTime", CREDENTIAL)));
    say("dernière fois, biométrie : " + attempt(() -> Reflect.call(biometrics, "getLastAuthenticationTime", STRONG)));
    Object texts = Reflect.call(biometrics, "getStrings", STRONG | CREDENTIAL);
    say("textes : " + attempt(() -> Reflect.call(texts, "getButtonLabel")) + ", " + attempt(() -> Reflect.call(texts, "getPromptMessage"))
        + ", " + attempt(() -> Reflect.call(texts, "getSettingName")));
    Object keyguard = Reflect.call(app, "getSystemService", "keyguard");
    say("appareil sûr : " + Reflect.call(keyguard, "isDeviceSecure") + ", écran sûr : " + Reflect.call(keyguard, "isKeyguardSecure")
        + ", verrouillé : " + Reflect.call(keyguard, "isDeviceLocked") + ", " + Reflect.call(keyguard, "isKeyguardLocked"));
    say("verrouillage d'écran annoncé : " + Reflect.call(app.getPackageManager(), "hasSystemFeature", "android.software.secure_lock_screen"));
    Object fingers = Reflect.call(app, "getSystemService", "fingerprint");
    say("empreintes : lecteur " + Reflect.call(fingers, "isHardwareDetected") + ", enregistrées " + Reflect.call(fingers, "hasEnrolledFingerprints"));
  }

  private static Intent confirmation(Context context) {
    return (Intent) Reflect.call(Reflect.call(context, "getSystemService", "keyguard"), "createConfirmDeviceCredentialIntent",
        "Ouvrir le coffre", "Pour voir les notes");
  }

  private static String confirm(Activity front, Intent intent) throws Exception {
    answer = new CompletableFuture<>();
    try {
      front.startActivityForResult(intent, 1);
    } catch (RuntimeException e) {
      return e.getClass().getSimpleName();
    }
    return String.valueOf(answer.get(LONGEST_MS, TimeUnit.MILLISECONDS));
  }

  private static SecretKey key(String alias, int seconds, int type) throws Exception {
    KeyGenerator g = KeyGenerator.getInstance("AES", "AndroidKeyStore");
    g.init(new KeyGenParameterSpec.Builder(alias, 3).setBlockModes("GCM").setEncryptionPaddings("NoPadding")
        .setUserAuthenticationRequired(true).setUserAuthenticationParameters(seconds, type).build());
    return g.generateKey();
  }

  private static Cipher cipher(SecretKey key) throws Exception {
    Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
    c.init(Cipher.ENCRYPT_MODE, key);
    return c;
  }

  private static String use(SecretKey key) {
    return attempt(() -> cipher(key).doFinal(new byte[5]).length + " octets");
  }

  /** ok, refus, ok, annule, epuise, occupe. */
  private static void ends(Context app, Activity front) throws Exception {
    say("biométrie seule : " + new Request(front, prompt(front, STRONG, "Jamais"), null).end());
    long before = SystemClock.elapsedRealtime();
    say("réussite : " + ask(front, "Un").end());
    Object biometrics = Reflect.call(app, "getSystemService", "biometric");
    long last = (Long) Reflect.call(biometrics, "getLastAuthenticationTime", CREDENTIAL);
    say("dernière fois juste : " + (last >= before && last <= SystemClock.elapsedRealtime())
        + ", biométrie : " + Reflect.call(biometrics, "getLastAuthenticationTime", STRONG));
    say("refus : " + ask(front, "Deux").end());
    say("puis réussite : " + ask(front, "Trois").end());
    say("annulée par la personne : " + ask(front, "Quatre").end());
    say("trop d'essais : " + ask(front, "Cinq").end());
    say("Windows occupé : " + ask(front, "Six").end());
    say("plus de réponse : " + ask(front, "Sept").end());
  }

  /** ok@60000, ok@60000, ok, ok@60000, ok, ok@60000, ok. */
  private static void interrupted(Context app, Activity front) throws Exception {
    Request first = ask(front, "Retirée");
    SystemClock.sleep(300);
    first.cancel.cancel();
    say("annulée par l'application : " + first.end());
    Request replaced = ask(front, "Remplacée");
    SystemClock.sleep(300);
    Request second = ask(front, "Seconde");
    say("deux à la fois : la première " + replaced.end() + ", la seconde " + second.end());
    Reflect.call(front, "startService", new Intent().setComponent(
        new ComponentName(front.getPackageName(), front.getPackageName() + ".DyingService")));
    SystemClock.sleep(4000);
    say("après la mort d'une autre : " + ask(front, "Vivante").end());
    Request behind = ask(front, "Derrière");
    SystemClock.sleep(300);
    Reflect.call(front, "moveTaskToBack", true);
    say("passée derrière : " + behind.end());
    SystemClock.sleep(500);
    say("demandée de derrière : " + ask(front, "Invisible").end());
  }

  /** ok, annule, refus, annule. */
  private static void confirmation(Context app, Activity front) throws Exception {
    Intent intent = confirmation(app);
    say("confirmation : " + (intent == null ? "rien" : intent.getAction() + ", " + intent.getPackage()));
    Intent direct = new Intent("android.app.action.CONFIRM_DEVICE_CREDENTIAL").setPackage("com.android.settings");
    say("par Settings : " + confirm(front, direct));
    for (String name : new String[] {".password.ConfirmDeviceCredentialActivity", ".ConfirmDeviceCredentialActivity"}) {
      say("par Settings, nommée : " + confirm(front, new Intent().setComponent(
          new ComponentName("com.android.settings", "com.android.settings" + name))));
    }
    if (intent == null) {
      say("sans code : " + confirm(front, new Intent("android.app.action.CONFIRM_DEVICE_CREDENTIAL")));
      return;
    }
    say("confirmée : " + confirm(front, intent));
    say("annulée : " + confirm(front, intent));
    say("refusée : " + confirm(front, intent));
    say("sans titre, annulée : " + confirm(front, new Intent(intent.getAction()).setPackage(intent.getPackage())));
  }

  /** ok, refus, ok. */
  private static void keys(Context app, Activity front) throws Exception {
    say("clé biométrique : " + attempt(() -> key("empreinte", 0, AUTH_BIOMETRIC_STRONG)));
    SecretKey timed = key("durée", 3, AUTH_DEVICE_CREDENTIAL);
    say("clé à durée, avant : " + use(timed));
    say("vérification : " + ask(front, "Durée").end());
    say("clé à durée, après : " + use(timed));
    SecretKey each = key("chaque", 0, AUTH_DEVICE_CREDENTIAL);
    say("clé à chaque usage, sans demander : " + use(each));
    Cipher refused = cipher(each), given = cipher(each), other = cipher(each);
    BiometricPrompt prompt = prompt(front, CREDENTIAL, "Chaque usage");
    say("refus : " + new Request(front, prompt, new BiometricPrompt.CryptoObject(refused)).end() + ", "
        + attempt(() -> refused.doFinal(new byte[5]).length));
    say("accord : " + new Request(front, prompt, new BiometricPrompt.CryptoObject(given)).end() + ", "
        + attempt(() -> given.doFinal(new byte[5]).length + " octets"));
    say("une autre opération : " + attempt(() -> other.doFinal(new byte[5]).length));
    SystemClock.sleep(4100);
    say("clé à durée, trop tard : " + use(timed));
    KeyStore store = KeyStore.getInstance("AndroidKeyStore");
    store.load(null);
    Object info = javax.crypto.SecretKeyFactory.getInstance("AES", "AndroidKeyStore")
        .getKeySpec((SecretKey) store.getKey("durée", null), android.security.keystore.KeyInfo.class);
    say("clé : authentification " + Reflect.call(info, "isUserAuthenticationRequired") + ", matérielle "
        + Reflect.call(info, "isInsideSecureHardware") + ", tenue par le matériel "
        + Reflect.call(info, "isUserAuthenticationRequirementEnforcedBySecureHardware"));
  }

  public static Object run(Object app) {
    return start(app, (c, a) -> {
      device(c, a);
      ends(c, a);
    });
  }

  public static final class Interrupted {
    private Interrupted() {}

    public static Object run(Object app) {
      return start(app, HelloProbe::interrupted);
    }
  }

  public static final class Confirmation {
    private Confirmation() {}

    public static Object run(Object app) {
      return start(app, HelloProbe::confirmation);
    }
  }

  public static final class Keys {
    private Keys() {}

    public static Object run(Object app) {
      return start(app, HelloProbe::keys);
    }
  }

  /**
   * LockPatternUtils, by which the system checks a PIN typed in one of its own screens: whoever asks, no PIN opens this device
   * or becomes its credential, and nothing is asked of the person. An application is not even answered.
   */
  public static final class Typed {
    private Typed() {}

    public static Object run(Object app) {
      new Thread(() -> {
        try {
          typed((Context) app);
        } catch (Throwable t) {
          say("échec " + t);
          t.printStackTrace();
        }
        ProcessLauncher.endFromProbe();
      }, "sonde").start();
      return Boolean.FALSE;
    }

    private static void typed(Context app) throws Exception {
      Object lock = Reflect.newInstance(Reflect.type("com.android.internal.widget.LockPatternUtils"), app);
      Class<?> credential = Reflect.type("com.android.internal.widget.LockscreenCredential");
      Object pin = Reflect.callStatic(credential, "createPin", "1234"), none = Reflect.callStatic(credential, "createNone");
      say("code : genre " + attempt(() -> Reflect.call(lock, "getCredentialTypeForUser", 0)));
      for (Object typed : new Object[] {pin, none}) {
        String what = typed == pin ? "un code" : "rien";
        say(what + ", vérifié : " + attempt(() -> matched(Reflect.call(lock, "checkCredential", typed, 0, null))));
        say(what + ", pour un jeton : " + attempt(() -> matched(Reflect.call(lock, "verifyCredential", typed, 0, 0))));
        say(what + ", pour un profil : " + attempt(() -> matched(Reflect.call(lock, "verifyTiedProfileChallenge", typed, 0, 0))));
        say(what + ", choisi : " + attempt(() -> Reflect.call(lock, "setLockCredential", typed, none, 0)));
      }
      say("poignée : " + attempt(() -> matched(Reflect.call(lock, "verifyGatekeeperPasswordHandle", 1L, 2L, 0))));
      say("après : genre " + attempt(() -> Reflect.call(lock, "getCredentialTypeForUser", 0)) + ", dernière fois "
          + attempt(() -> Reflect.call(Reflect.call(app, "getSystemService", "biometric"), "getLastAuthenticationTime", CREDENTIAL)));
    }

    private static String matched(Object response) {
      return response == null ? "sans réponse" : Boolean.TRUE.equals(Reflect.call(response, "isMatched")) ? "accepté" : "refusé";
    }
  }

  /** On a PC where Windows Hello is not set up: nothing is ever asked. */
  public static final class None {
    private None() {}

    public static Object run(Object app) {
      return start(app, (c, a) -> {
        device(c, a);
        say("demande : " + ask(a, "Jamais").end());
        confirmation(c, a);
        say("clé : " + attempt(() -> key("durée", 3, AUTH_DEVICE_CREDENTIAL)));
      });
    }
  }
}
