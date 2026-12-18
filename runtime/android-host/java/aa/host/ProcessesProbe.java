package aa.host;

import android.os.Binder;
import android.os.IBinder;
import android.os.Parcel;
import android.os.RemoteException;
import android.os.ServiceManager;

/**
 * Processes (ADR-011): starts a child process, which boots its own runtime and links to this one,
 * then calls from there (child()) a test service of this process, the real package manager
 * through its AIDL interface, and a service that calls it back while it waits (a nested
 * transaction on the waiting thread); then ends it.
 */
public final class ProcessesProbe {
  private ProcessesProbe() {}

  private static final Object done = new Object();
  private static boolean finished;
  private static final StringBuilder oneway = new StringBuilder();
  private static final Object died = new Object();
  private static boolean childDied;

  /** The test service of the first process. */
  static final class Echo extends Binder {
    @Override
    protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
      if (code == 1) {
        boolean other = Binder.getCallingPid() != android.os.Process.myPid();
        reply.writeString("écho « " + data.readString() + " », appelant uid " + Binder.getCallingUid()
            + ", autre processus " + other);
        return true;
      }
      if (code == 2) {  // calls back the binder it receives, while its caller waits
        IBinder callback = data.readStrongBinder();
        callback.linkToDeath(() -> {
          synchronized (died) {
            childDied = true;
            died.notifyAll();
          }
        }, 0);
        Parcel d = Parcel.obtain();
        Parcel r = Parcel.obtain();
        d.writeString("rappel");
        callback.transact(1, d, r, 0);
        reply.writeString("le rappel a répondu « " + r.readString() + " »");
        d.recycle();
        r.recycle();
        return true;
      }
      if (code == 4) {  // oneway, in the order sent
        synchronized (oneway) {
          oneway.append(oneway.length() == 0 ? "" : ",").append(data.readString());
        }
        return true;
      }
      if (code == 5) {  // a later synchronous call may overtake pending oneway ones (as on Android)
        synchronized (oneway) {
          long until = System.currentTimeMillis() + 30_000;
          while (oneway.toString().split(",").length < 4 && System.currentTimeMillis() < until) {
            try {
              oneway.wait(100);
            } catch (InterruptedException e) {
              break;
            }
          }
          reply.writeString(oneway.toString());
        }
        return true;
      }
      if (code == 3) {
        synchronized (done) {
          finished = true;
          done.notifyAll();
        }
        return true;
      }
      return super.onTransact(code, data, reply, flags);
    }
  }

  public static void main(String[] args) throws Exception {
    ServiceManager.addService("aa.test.echo", new Echo());
    long t0 = System.nanoTime();
    int pid = Processes.start(ownPackage() + ":remote", ProcessesProbe.class.getName());
    System.err.println("I/AnyAndroid: processus enfant relié en " + (System.nanoTime() - t0) / 1_000_000 + " ms");
    synchronized (done) {
      long until = System.currentTimeMillis() + 120_000;
      while (!finished && System.currentTimeMillis() < until) done.wait(1000);
    }
    System.out.println("processus : enfant terminé " + finished + ", code " + Processes.stop(pid));
    synchronized (died) {
      long until = System.currentTimeMillis() + 30_000;
      while (!childDied && System.currentTimeMillis() < until) died.wait(1000);
    }
    System.out.println("processus : mort de l'enfant notifiée (linkToDeath) " + childDied);
  }

  /** The package of this process's uid, from the package manager. */
  private static String ownPackage() throws Exception {
    Object pm = Class.forName("android.app.ActivityThread").getMethod("getPackageManager").invoke(null);
    String[] names = (String[]) pm.getClass().getMethod("getPackagesForUid", int.class).invoke(pm, android.os.Process.myUid());
    return names[0];
  }

  /** In the child process. */
  public static void child() throws Exception {
    IBinder echo = ServiceManager.getService("aa.test.echo");
    System.out.println("enfant : service « aa.test.echo » vu comme " + echo.getClass().getName());
    Parcel d = Parcel.obtain();
    Parcel r = Parcel.obtain();
    d.writeString("bonjour");
    echo.transact(1, d, r, 0);
    System.out.println("enfant : " + r.readString());
    Object pm = Class.forName("android.app.ActivityThread").getMethod("getPackageManager").invoke(null);
    Object info = pm.getClass().getMethod("getPackageInfo", String.class, long.class, int.class)
        .invoke(pm, ownPackage(), 0L, 0);
    System.out.println("enfant : gestionnaire de paquets " + pm.getClass().getName() + ", paquet "
        + info.getClass().getField("packageName").get(info));
    Binder callback = new Binder() {
      @Override
      protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) {
        reply.writeString("enfant, « " + data.readString() + " » reçu de uid " + Binder.getCallingUid()
            + " sur le fil « " + Thread.currentThread().getName() + " »");
        return true;
      }
    };
    Parcel d2 = Parcel.obtain();
    Parcel r2 = Parcel.obtain();
    d2.writeStrongBinder(callback);
    echo.transact(2, d2, r2, 0);
    System.out.println("enfant : " + r2.readString());
    for (String s : new String[] {"a", "b", "c", "d"}) {
      Parcel o = Parcel.obtain();
      o.writeString(s);
      echo.transact(4, o, null, 1);  // FLAG_ONEWAY
    }
    Parcel r3 = Parcel.obtain();
    echo.transact(5, Parcel.obtain(), r3, 0);
    System.out.println("enfant : appels oneway reçus dans l'ordre « " + r3.readString() + " »");
    echo.transact(3, Parcel.obtain(), Parcel.obtain(), 0);
  }
}
