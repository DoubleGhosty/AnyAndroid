package aa.host;

import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;

/**
 * AccountManager.getAccountsByTypeAndFeatures asked from several threads at once in accounts-demo (e2e
 * process-accounts-questions), as Google's applications ask at start whether the account has a service: each question
 * binds the authenticator's service, asks it (hasFeatures), then unbinds. The threads do not wait for each other: the
 * service is stopped by one question while another starts or binds it. Every question must be answered.
 */
public final class AccountQuestionsProbe {
  private AccountQuestionsProbe() {}

  private static final String TYPE = "com.anyandroid.demo";
  private static final int THREADS = 3, QUESTIONS = 100;
  /** An answer takes some milliseconds: after this long, it is lost. */
  private static final long LOST_SECONDS = 20;

  public static Object run(Object application) {
    new Thread(() -> {
      try {
        ask(application);
      } catch (Throwable t) {
        t.printStackTrace(System.out);
      }
      ProcessLauncher.endFromProbe();
    }, "probe").start();
    return Boolean.FALSE;
  }

  private static void ask(Object application) throws Exception {
    Object manager = Reflect.callStatic(Reflect.type("android.accounts.AccountManager"), "get", application);
    Object account = Reflect.newInstance(Reflect.type("android.accounts.Account"), "questions@example.com", TYPE);
    Reflect.call(manager, "addAccountExplicitly", account, "secret", null);
    AtomicInteger found = new AtomicInteger(), none = new AtomicInteger(), lost = new AtomicInteger();
    Thread[] threads = new Thread[THREADS];
    for (int t = 0; t < THREADS; t++) {
      // The sample's authenticator knows every feature but "service_absent".
      String feature = t == 0 ? "service_absent" : "service_" + t;
      threads[t] = new Thread(() -> {
        for (int i = 0; i < QUESTIONS && lost.get() == 0; i++) {
          try {
            Object future = Reflect.call(manager, "getAccountsByTypeAndFeatures", TYPE, new String[] {feature}, null, null);
            Object[] accounts = (Object[]) Reflect.call(future, "getResult", LOST_SECONDS, TimeUnit.SECONDS);
            boolean has = false;
            for (Object a : accounts) has |= a.equals(account);
            (has ? found : none).incrementAndGet();
          } catch (RuntimeException e) {
            Throwable cause = e;
            while (cause.getCause() != null) cause = cause.getCause();
            System.out.println("questions : " + feature + " n° " + i + " sans réponse (" + cause + ")");
            lost.incrementAndGet();
          }
        }
      }, "question-" + feature);
    }
    for (Thread t : threads) t.start();
    for (Thread t : threads) t.join();
    System.out.println("questions : " + found + " avec le compte, " + none + " sans, " + lost + " sans réponse");
  }
}
