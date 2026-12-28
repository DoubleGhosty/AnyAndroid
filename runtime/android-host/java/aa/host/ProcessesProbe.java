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
 * transaction on the waiting thread); both processes write one SQLite database at once (WAL
 * mode), and a write of the child waits for the parent's exclusive transaction; then ends it.
 * Then, between two children: one ends while it answers the other, which must be told.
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
      if (code == 6) {  // the parent's writes, while the child writes its own
        writer = new Thread(() -> insertRows("parent"), "writer");
        writer.start();
        return true;
      }
      if (code == 7) {  // the parent's writes done: what it reads
        try {
          writer.join(60_000);
        } catch (InterruptedException e) {
          Thread.currentThread().interrupt();
        }
        reply.writeString(counts());
        return true;
      }
      if (code == 8) {  // an exclusive transaction of the parent, held until code 9
        Thread holder = new Thread(() -> {
          android.database.sqlite.SQLiteDatabase db = open();
          db.beginTransaction();  // BEGIN EXCLUSIVE
          db.execSQL("INSERT INTO t VALUES ('parent', -1)");
          synchronized (exclusive) {
            held = true;
            exclusive.notifyAll();
            long until = System.currentTimeMillis() + 60_000;
            while (held && System.currentTimeMillis() < until) {
              try {
                exclusive.wait(100);
              } catch (InterruptedException e) {
                break;
              }
            }
          }
          db.setTransactionSuccessful();
          db.endTransaction();
          synchronized (exclusive) {
            exclusive.notifyAll();
          }
        }, "exclusive");
        synchronized (exclusive) {
          holder.start();
          while (!held) {
            try {
              exclusive.wait(100);
            } catch (InterruptedException e) {
              break;
            }
          }
        }
        exclusiveThread = holder;
        return true;
      }
      if (code == 9) {  // the exclusive transaction ends
        synchronized (exclusive) {
          held = false;
          exclusive.notifyAll();
        }
        try {
          exclusiveThread.join(30_000);
        } catch (InterruptedException e) {
          Thread.currentThread().interrupt();
        }
        return true;
      }
      if (code == 10) {  // a SharedMemory written here, sent to the child (its section, duplicated)
        try {
          Class<?> shm = Class.forName("android.os.SharedMemory");
          sharedMemory = shm.getMethod("create", String.class, int.class).invoke(null, "aa-processes", 4096);
          sharedBuffer = (java.nio.ByteBuffer) shm.getMethod("mapReadWrite").invoke(sharedMemory);
          byte[] text = "écrit par le parent".getBytes(java.nio.charset.StandardCharsets.UTF_8);
          sharedBuffer.put(0, (byte) text.length);
          for (int i = 0; i < text.length; i++) sharedBuffer.put(1 + i, text[i]);
          Reflect.call(reply, "writeParcelable", sharedMemory, 0);
        } catch (ReflectiveOperationException e) {
          throw new IllegalStateException(e);
        }
        return true;
      }
      if (code == 11) {  // what the child wrote, read in this process's own mapping
        int n = sharedBuffer.get(2048);
        byte[] text = new byte[Math.max(0, n)];
        for (int i = 0; i < text.length; i++) text[i] = sharedBuffer.get(2049 + i);
        reply.writeString(new String(text, java.nio.charset.StandardCharsets.UTF_8));
        return true;
      }
      if (code == 12) {  // blobs: 100 000 bytes (an ashmem region) and 1 000 bytes (in place)
        Reflect.call(reply, "writeBlob", (Object) blob(100_000));
        Reflect.call(reply, "writeBlob", (Object) blob(1_000));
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

  /** n bytes of a known pattern, for Parcel blobs. */
  static byte[] blob(int n) {
    byte[] b = new byte[n];
    for (int i = 0; i < n; i++) b[i] = (byte) (i * 31 + 7);
    return b;
  }

  private static Object sharedMemory;
  private static java.nio.ByteBuffer sharedBuffer;

  private static Thread writer;
  private static Thread exclusiveThread;
  private static final Object exclusive = new Object();
  private static boolean held;
  private static final int ROWS = 200;

  /** The database both processes open (a file of the shared sandbox). */
  static android.database.sqlite.SQLiteDatabase open() {
    java.io.File dir = new java.io.File(System.getProperty("java.io.tmpdir"), "aa-processes");
    dir.mkdirs();
    android.database.sqlite.SQLiteDatabase db =
        android.database.sqlite.SQLiteDatabase.openOrCreateDatabase(new java.io.File(dir, "partage.db"), null);
    db.enableWriteAheadLogging();
    return db;
  }

  /** ROWS rows of `who`, each in its own transaction (each commit takes the write lock). */
  static void insertRows(String who) {
    android.database.sqlite.SQLiteDatabase db = open();
    for (int i = 0; i < ROWS; i++) db.execSQL("INSERT INTO t VALUES (?, ?)", new Object[] {who, i});
    db.close();
  }

  /** The rows of each process, as this process reads them. */
  static String counts() {
    android.database.sqlite.SQLiteDatabase db = open();
    android.database.Cursor c = db.rawQuery("SELECT who, COUNT(*) FROM t WHERE n >= 0 GROUP BY who ORDER BY who", null);
    StringBuilder out = new StringBuilder();
    while (c.moveToNext()) out.append(out.length() == 0 ? "" : ", ").append(c.getString(0)).append(" ").append(c.getString(1));
    c.close();
    db.close();
    return out.toString();
  }

  public static void main(String[] args) throws Exception {
    ServiceManager.addService("aa.test.echo", new Echo());
    java.io.File dir = new java.io.File(System.getProperty("java.io.tmpdir"), "aa-processes");
    android.database.sqlite.SQLiteDatabase.deleteDatabase(new java.io.File(dir, "partage.db"));
    android.database.sqlite.SQLiteDatabase db = open();
    db.execSQL("CREATE TABLE t (who TEXT, n INTEGER)");
    db.close();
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
    synchronized (done) {
      finished = false;
    }
    Processes.start(ownPackage() + ":mourant", Dying.class.getName());
    long until = System.currentTimeMillis() + 60_000;
    while (ServiceManager.checkService(DYING) == null && System.currentTimeMillis() < until) Thread.sleep(20);
    int asking = Processes.start(ownPackage() + ":appelant", Asking.class.getName());
    synchronized (done) {
      until = System.currentTimeMillis() + 60_000;
      while (!finished && System.currentTimeMillis() < until) done.wait(1000);
    }
    System.out.println("processus : l'appelant a fini " + finished + ", code " + Processes.stop(asking));
  }

  private static final String DYING = "aa.test.mourant";

  /** A child whose service kills its own process instead of answering. */
  public static final class Dying {
    public static void child() {
      ServiceManager.addService(DYING, new Binder() {
        @Override
        protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
          if (code != 1) return super.onTransact(code, data, reply, flags);
          android.os.Process.killProcess(android.os.Process.myPid());
          return true;
        }
      });
    }
  }

  /** The child that calls it, by way of the first process. */
  public static final class Asking {
    private interface Call {
      void run() throws RemoteException;
    }

    private static String outcome(Call call) {
      try {
        call.run();
        return "aucune erreur";
      } catch (RemoteException | RuntimeException e) {
        return e.getClass().getSimpleName();
      }
    }

    public static void child() throws Exception {
      IBinder dying = ServiceManager.getService(DYING);
      java.util.concurrent.CountDownLatch told = new java.util.concurrent.CountDownLatch(1);
      dying.linkToDeath(told::countDown, 0);
      System.out.println("entre enfants : service de l'autre vivant " + dying.isBinderAlive());
      System.out.println("entre enfants : l'autre meurt avant de répondre : "
          + outcome(() -> dying.transact(1, Parcel.obtain(), Parcel.obtain(), 0)));
      System.out.println("entre enfants : mort notifiée " + told.await(30, java.util.concurrent.TimeUnit.SECONDS)
          + ", vivant " + dying.isBinderAlive() + ", répond " + dying.pingBinder());
      System.out.println("entre enfants : ensuite, appel " + outcome(() -> dying.transact(1, Parcel.obtain(), Parcel.obtain(), 0))
          + ", appel oneway " + outcome(() -> dying.transact(1, Parcel.obtain(), null, 1 /* IBinder.FLAG_ONEWAY */))
          + ", linkToDeath " + outcome(() -> dying.linkToDeath(() -> {}, 0)));
      ServiceManager.getService("aa.test.echo").transact(3, Parcel.obtain(), Parcel.obtain(), 0);
    }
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
    // SQLite between the processes: both write at once, each sees all the rows.
    echo.transact(6, Parcel.obtain(), null, 1);  // FLAG_ONEWAY: the parent writes meanwhile
    insertRows("enfant");
    Parcel r4 = Parcel.obtain();
    echo.transact(7, Parcel.obtain(), r4, 0);
    System.out.println("enfant : SQLite, lignes lues par le parent « " + r4.readString() + " », par l'enfant « "
        + counts() + " »");
    // The parent's exclusive transaction: the child's write waits (busy timeout), then fails.
    echo.transact(8, Parcel.obtain(), Parcel.obtain(), 0);
    android.database.sqlite.SQLiteDatabase db = open();
    String outcome;
    try {
      db.execSQL("INSERT INTO t VALUES ('enfant', -2)");
      outcome = "écrite";
    } catch (RuntimeException e) {
      outcome = e.getClass().getSimpleName();
    }
    echo.transact(9, Parcel.obtain(), Parcel.obtain(), 0);
    db.execSQL("INSERT INTO t VALUES ('enfant', -3)");
    System.out.println("enfant : SQLite, écriture pendant la transaction exclusive du parent : " + outcome
        + " ; après : écrite");
    db.close();
    // Shared memory: the parent's SharedMemory mapped here reads its text; the child's text,
    // written in this mapping, is read back by the parent in its own.
    Parcel r5 = Parcel.obtain();
    echo.transact(10, Parcel.obtain(), r5, 0);
    Object shm = Reflect.call(r5, "readParcelable", ProcessesProbe.class.getClassLoader());
    java.nio.ByteBuffer mine = (java.nio.ByteBuffer) shm.getClass().getMethod("mapReadWrite").invoke(shm);
    int size = (Integer) shm.getClass().getMethod("getSize").invoke(shm);
    byte[] got = new byte[mine.get(0)];
    for (int i = 0; i < got.length; i++) got[i] = mine.get(1 + i);
    byte[] text = "écrit par l'enfant".getBytes(java.nio.charset.StandardCharsets.UTF_8);
    mine.put(2048, (byte) text.length);
    for (int i = 0; i < text.length; i++) mine.put(2049 + i, text[i]);
    Parcel r6 = Parcel.obtain();
    echo.transact(11, Parcel.obtain(), r6, 0);
    System.out.println("enfant : SharedMemory de " + size + " octets, lu « "
        + new String(got, java.nio.charset.StandardCharsets.UTF_8) + " », le parent lit « " + r6.readString() + " »");
    // Parcel blobs (Parcel.writeBlob/readBlob): the large one crosses as a shared memory region.
    Parcel r7 = Parcel.obtain();
    echo.transact(12, Parcel.obtain(), r7, 0);
    boolean fds = (Boolean) Reflect.call(r7, "hasFileDescriptors");
    byte[] large = (byte[]) Reflect.call(r7, "readBlob");
    byte[] small = (byte[]) Reflect.call(r7, "readBlob");
    System.out.println("enfant : blobs de " + large.length + " et " + small.length + " octets, identiques "
        + (java.util.Arrays.equals(large, blob(100_000)) && java.util.Arrays.equals(small, blob(1_000)))
        + ", descripteur dans la réponse " + fds);
    echo.transact(3, Parcel.obtain(), Parcel.obtain(), 0);
  }
}
