package aa.host;

import aa.host.probe.Hidden;
import android.system.Os;
import android.system.OsConstants;
import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileDescriptor;
import java.io.IOException;
import java.io.ObjectInputStream;
import java.io.ObjectOutputStream;
import java.io.ObjectStreamClass;
import java.io.Serializable;
import java.lang.annotation.Annotation;
import java.lang.annotation.Retention;
import java.lang.annotation.RetentionPolicy;
import java.lang.invoke.MethodHandle;
import java.lang.invoke.MethodHandles;
import java.lang.invoke.MethodType;
import java.lang.invoke.VarHandle;
import java.lang.invoke.WrongMethodTypeException;
import java.lang.reflect.Field;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.lang.reflect.TypeVariable;
import java.math.BigInteger;
import java.nio.ByteBuffer;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.nio.file.StandardOpenOption;
import java.time.Instant;
import java.time.ZoneId;
import java.time.ZonedDateTime;
import java.time.format.DateTimeFormatter;
import java.util.Arrays;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.TimeZone;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * Self-test of the libcore paths added to AnyAndroid on 17 October (G2), on AOSP's real libcore:
 * scatter-gather I/O, MethodHandle invocation, annotations and generic signatures, reflection
 * access checks, invoke-custom and method handle constants, serialization, environment and
 * processes, time zones and the remaining POSIX calls. Each line is what Android prints; a
 * failure prints its class.
 */
public final class LibcoreProbe {
  private LibcoreProbe() {}

  interface Check {
    String run() throws Throwable;
  }
  // true prints the stack of each failure (debugging a check, never committed).
  static final boolean DEBUG = false;

  static void check(String what, Check c) {
    String result;
    try {
      result = c.run();
    } catch (Throwable t) {
      result = "échec : " + t.getClass().getName();  // messages differ from ART's
      if (DEBUG) {
        System.out.println(t);
        for (StackTraceElement e : t.getStackTrace()) System.out.println("  " + e);
      }
    }
    System.out.println(what + " : " + result);
  }

  public static void main(String[] args) {
    scatterGather();
    methodHandles();
    annotations();
    proxies();
    access();
    invokeDynamic();
    smallNatives();
    bigIntegers();
    threads();
    stacks();
    dexFilesInMemory();
    permissions();
    finalizers();
    expat();
    watchService();
    fifos();
    virtualThreads();
    unicode();
    timeZones();
    posix();
    unixSockets();
    byteViews();
    formats();
  }

  // --- String.format: java.util.Formatter, as DeskClock formats "Alarm set for …" ------------

  static void formats() {
    // An explicit index does not move the ordinary one: %05.1f takes the first argument.
    check("String.format", () -> String.format(java.util.Locale.US, "%05.1f|%,d|%-4s|%x|%b|%%|%6$s-%3$s",
        3.14159, 1234567, "x", 255, null, "b")
        + " ; sans Locale " + String.format("%2$s %1$s %3$03d", "jours", 2, 7)
        + " ; index ordinaire après index explicite " + outcome(() -> String.format("%2$s %s", "a", 1.5).length()));
  }

  // --- VarHandle views of byte arrays and buffers (ART's ByteArrayViewVarHandle) ------------

  static String outcome(Runnable r) {
    try {
      r.run();
      return "permis";
    } catch (RuntimeException e) {
      return e.getClass().getSimpleName();
    }
  }

  static void byteViews() {
    check("UUID.toString", () -> new java.util.UUID(0x0123456789abcdefL, 0xfedcba9876543210L).toString());
    check("vues d'octets", () -> {
      VarHandle bigInt = MethodHandles.byteArrayViewVarHandle(int[].class, java.nio.ByteOrder.BIG_ENDIAN);
      VarHandle littleLong = MethodHandles.byteArrayViewVarHandle(long[].class, java.nio.ByteOrder.LITTLE_ENDIAN);
      VarHandle littleInt = MethodHandles.byteArrayViewVarHandle(int[].class, java.nio.ByteOrder.LITTLE_ENDIAN);
      VarHandle floats = MethodHandles.byteArrayViewVarHandle(float[].class, java.nio.ByteOrder.LITTLE_ENDIAN);
      byte[] b = new byte[16];
      bigInt.set(b, 1, 0x01020304);  // unaligned plain set
      String big = Arrays.toString(Arrays.copyOf(b, 6)) + " relu " + Integer.toHexString((int) bigInt.get(b, 1));
      boolean cas = littleLong.compareAndSet(b, 4, 4L, 0x1122334455667788L);  // byte 4 holds 4; ART: 12 + 4 is a multiple of 8
      String low = Integer.toHexString(b[4] & 0xff);
      String unaligned = outcome(() -> littleLong.compareAndSet(b, 0, 0L, 1L));
      int old = (int) littleInt.getAndAdd(b, 12, 5);
      int now = (int) littleInt.get(b, 12);
      String add = outcome(() -> floats.getAndAdd(b, 0, 1f));
      String bounds = outcome(() -> bigInt.get(b, 14));
      return "big-endian " + big + " ; CAS long aligné " + cas + ", octet bas " + low + ", non aligné " + unaligned
          + " ; getAndAdd " + old + " puis " + now + ", sur float " + add + " ; hors bornes " + bounds;
    });
    check("vues de ByteBuffer", () -> {
      VarHandle shorts = MethodHandles.byteBufferViewVarHandle(short[].class, java.nio.ByteOrder.BIG_ENDIAN);
      ByteBuffer heap = ByteBuffer.allocate(8);
      shorts.set(heap, 2, (short) 0x1234);
      ByteBuffer slice = heap.position(2).slice();
      ByteBuffer direct = ByteBuffer.allocateDirect(8);
      shorts.set(direct, 6, (short) -2);
      String readOnly = outcome(() -> shorts.set(heap.asReadOnlyBuffer(), 0, (short) 1));
      return "tas " + heap.get(2) + "," + heap.get(3) + ", tranche " + Integer.toHexString((short) shorts.get(slice, 0))
          + ", direct " + direct.get(6) + "," + direct.get(7) + " relu " + (short) shorts.get(direct, 6)
          + ", lecture seule " + readOnly;
    });
  }

  // --- Scatter-gather I/O (readv, writev) -----------------------------------------------

  static File scratch(String name) {
    return new File(System.getProperty("java.io.tmpdir"), name);
  }

  static String text(ByteBuffer b) {
    b.flip();
    byte[] out = new byte[b.remaining()];
    b.get(out);
    return new String(out, StandardCharsets.UTF_8);
  }

  static void scatterGather() {
    check("FileChannel, écriture groupée", () -> {
      File f = scratch("aa-gather.bin");
      try (FileChannel ch = FileChannel.open(f.toPath(), StandardOpenOption.CREATE, StandardOpenOption.WRITE,
          StandardOpenOption.READ, StandardOpenOption.TRUNCATE_EXISTING)) {
        ByteBuffer direct = ByteBuffer.allocateDirect(5);
        direct.put("jour,".getBytes(StandardCharsets.UTF_8)).flip();
        long written = ch.write(new ByteBuffer[] {
            ByteBuffer.wrap("Bon".getBytes(StandardCharsets.UTF_8)), direct,
            ByteBuffer.wrap(" monde".getBytes(StandardCharsets.UTF_8))});
        ch.position(0);
        ByteBuffer a = ByteBuffer.allocate(4);
        ByteBuffer b = ByteBuffer.allocateDirect(10);
        long read = ch.read(new ByteBuffer[] {a, b});
        return written + " octets écrits, " + read + " lus : « " + text(a) + "|" + text(b) + " »";
      }
    });
    check("Os.writev et Os.readv", () -> {
      File f = scratch("aa-iov.bin");
      FileDescriptor fd = Os.open(f.getPath(), OsConstants.O_RDWR | OsConstants.O_CREAT | OsConstants.O_TRUNC, 0600);
      try {
        byte[] head = "xxAndroid".getBytes(StandardCharsets.UTF_8);
        ByteBuffer tail = ByteBuffer.allocateDirect(8);
        tail.put(" 17".getBytes(StandardCharsets.UTF_8));
        int written = Os.writev(fd, new Object[] {head, tail}, new int[] {2, 0}, new int[] {7, 3});
        Os.lseek(fd, 0, OsConstants.SEEK_SET);
        byte[] first = new byte[4];
        ByteBuffer second = ByteBuffer.allocateDirect(16);
        int read = Os.readv(fd, new Object[] {first, second}, new int[] {0, 2}, new int[] {4, 14});
        byte[] rest = new byte[read - 4];
        for (int i = 0; i < rest.length; i++) rest[i] = second.get(2 + i);
        return written + " écrits, " + read + " lus : « " + new String(first, StandardCharsets.UTF_8) + "|"
            + new String(rest, StandardCharsets.UTF_8) + " »";
      } finally {
        Os.close(fd);
      }
    });
  }

  // --- MethodHandle (invoke-polymorphic) ----------------------------------------------

  static final class Point {
    int x = 4;
    static long created;

    Point() {}

    Point(int x) {
      this.x = x;
      created++;
    }

    int scaled(int by) {
      return x * by;
    }
  }

  static void methodHandles() {
    MethodHandles.Lookup lookup = MethodHandles.lookup();
    check("invokeExact, méthode virtuelle", () -> {
      MethodHandle concat = lookup.findVirtual(String.class, "concat", MethodType.methodType(String.class, String.class));
      return (String) concat.invokeExact("Méthode", "Handle");
    });
    check("invokeExact, type différent", () -> {
      MethodHandle concat = lookup.findVirtual(String.class, "concat", MethodType.methodType(String.class, String.class));
      Object r = (Object) concat.invokeExact("a", "b");
      return "accepté à tort : " + r;
    });
    check("invoke, élargissement int vers long", () -> {
      MethodHandle max = lookup.findStatic(Math.class, "max", MethodType.methodType(long.class, long.class, long.class));
      long r = (long) max.invoke(3, 7L);
      Object boxed = max.invoke(Integer.valueOf(9), 2L);
      return r + " puis " + boxed + " (" + boxed.getClass().getSimpleName() + ")";
    });
    check("invoke, rétrécissement long vers int", () -> {
      MethodHandle max = lookup.findStatic(Math.class, "max", MethodType.methodType(long.class, long.class, long.class));
      int r = (int) max.invoke(1L, 2L);
      return "accepté à tort : " + r;
    });
    check("champs et constructeur", () -> {
      MethodHandle getter = lookup.findGetter(Point.class, "x", int.class);
      MethodHandle setter = lookup.findSetter(Point.class, "x", int.class);
      MethodHandle ctor = lookup.findConstructor(Point.class, MethodType.methodType(void.class, int.class));
      MethodHandle count = lookup.findStaticGetter(Point.class, "created", long.class);
      Point p = (Point) ctor.invokeExact(6);
      setter.invokeExact(p, (int) getter.invokeExact(p) + 1);
      return "x = " + p.x + ", créés " + (long) count.invokeExact();
    });
    check("bindTo et insertArguments", () -> {
      MethodHandle scaled = lookup.findVirtual(Point.class, "scaled", MethodType.methodType(int.class, int.class));
      MethodHandle bound = scaled.bindTo(new Point());
      MethodHandle triple = MethodHandles.insertArguments(scaled, 1, 3);
      return (int) bound.invokeExact(5) + " et " + (int) triple.invokeExact(new Point(2));
    });
    check("asType et filterReturnValue", () -> {
      MethodHandle length = lookup.findVirtual(String.class, "length", MethodType.methodType(int.class));
      MethodHandle generic = length.asType(MethodType.methodType(Object.class, Object.class));
      MethodHandle toStr = lookup.findStatic(Integer.class, "toString", MethodType.methodType(String.class, int.class));
      MethodHandle described = MethodHandles.filterReturnValue(length, toStr);
      return generic.invoke((Object) "quatre") + " et « " + (String) described.invokeExact("cinq!") + " »";
    });
  }

  // --- Annotations and generic signatures ------------------------------------------------

  @Retention(RetentionPolicy.RUNTIME)
  @interface Note {
    String value();

    int level() default 3;

    String[] tags() default {};
  }

  @Retention(RetentionPolicy.RUNTIME)
  @interface Marker {}

  @Note(value = "classe", tags = {"a", "b"})
  @Marker
  static class Annotated {
    @Note("champ")
    List<String> names;

    @Note(value = "méthode", level = 7)
    <T extends Number> Map<String, T> pick(@Note("paramètre") T x, int y) {
      return null;
    }
  }

  static void annotations() {
    check("annotation de classe", () -> {
      Note n = Annotated.class.getAnnotation(Note.class);
      return n.value() + ", niveau " + n.level() + ", étiquettes " + Arrays.toString(n.tags()) + ", Marker "
          + Annotated.class.isAnnotationPresent(Marker.class) + ", toutes "
          + Annotated.class.getDeclaredAnnotations().length;
    });
    check("toString, equals, hashCode", () -> {
      Note a = Annotated.class.getAnnotation(Note.class);
      Note b = Annotated.class.getAnnotation(Note.class);
      return a + ", égales " + a.equals(b) + ", même hash " + (a.hashCode() == b.hashCode()) + ", type "
          + a.annotationType().getSimpleName();
    });
    check("champ et méthode", () -> {
      Field f = Annotated.class.getDeclaredField("names");
      Method m = Annotated.class.getDeclaredMethod("pick", Number.class, int.class);
      Annotation[][] params = m.getParameterAnnotations();
      return f.getAnnotation(Note.class).value() + ", " + m.getAnnotation(Note.class).value() + " niveau "
          + m.getAnnotation(Note.class).level() + ", paramètres " + ((Note) params[0][0]).value() + " / "
          + params[1].length;
    });
    check("signatures génériques", () -> {
      Field f = Annotated.class.getDeclaredField("names");
      Method m = Annotated.class.getDeclaredMethod("pick", Number.class, int.class);
      TypeVariable<Method> t = m.getTypeParameters()[0];
      return f.getGenericType() + " ; " + m.getGenericReturnType() + " ; " + t.getName() + " étend "
          + Arrays.toString(t.getBounds()) + " ; paramètre " + m.getGenericParameterTypes()[0];
    });
  }

  // --- Dynamic proxies (java.lang.reflect.Proxy, which ART's annotations rely on) ---------

  static void proxies() {
    check("Proxy.newProxyInstance", () -> {
      InvocationHandler h = (proxy, method, args) ->
          method.getName().equals("compareTo") ? Integer.valueOf(((String) args[0]).length()) : null;
      @SuppressWarnings("unchecked")
      Comparable<String> c = (Comparable<String>) Proxy.newProxyInstance(
          LibcoreProbe.class.getClassLoader(), new Class<?>[] {Comparable.class}, h);
      return "compareTo(« seize ») = " + c.compareTo("seize") + ", classe mandataire "
          + Proxy.isProxyClass(c.getClass());
    });
  }

  // --- Reflection access checks (ART's VerifyAccess, for members not opened by
  // setAccessible) ---------------------------------------------------------------------------

  /** The message of the IllegalAccessException that `c` throws, which is ART's. */
  static String denied(Check c) throws Throwable {
    try {
      return "permis : " + c.run();
    } catch (IllegalAccessException e) {
      return e.getMessage();
    }
  }

  private static String own() {
    return "privée";
  }

  /** A subclass of Hidden in another package: protected members, as ART checks them. */
  static final class Sub extends Hidden {
    static String probe() throws Throwable {
      Field depth = Hidden.class.getDeclaredField("depth");
      Field level = Hidden.class.getDeclaredField("level");
      return "depth " + denied(() -> String.valueOf(depth.getInt(new Sub()))) + " ; level "
          + denied(() -> String.valueOf(level.getInt(null)));
    }
  }

  static void access() {
    check("méthode privée d'une autre classe", () -> {
      Method m = Hidden.class.getDeclaredMethod("secret");
      String before = denied(() -> (String) m.invoke(null));
      m.setAccessible(true);
      return before + " ; après setAccessible : " + m.invoke(null);
    });
    check("méthode privée de la même classe", () ->
        denied(() -> (String) LibcoreProbe.class.getDeclaredMethod("own").invoke(null)));
    check("champ de paquet d'une autre classe", () ->
        denied(() -> String.valueOf(Hidden.class.getDeclaredField("packageCount").getInt(new Sub()))));
    check("champs protégés depuis une sous-classe", Sub::probe);
    check("classe de paquet d'un autre paquet", () -> denied(() ->
        String.valueOf(Class.forName("aa.host.probe.PackagePrivate").getDeclaredConstructor().newInstance())));
    check("constructeur protégé d'une classe publique", () -> denied(() ->
        Hidden.class.getDeclaredConstructor().newInstance().getClass().getName()));
    // Class methods whose libcore bytecode reads ART fields (accessFlags, ifTable...).
    check("AtomicIntegerFieldUpdater", () -> {
      java.util.concurrent.atomic.AtomicIntegerFieldUpdater<Counter> updater =
          java.util.concurrent.atomic.AtomicIntegerFieldUpdater.newUpdater(Counter.class, "value");
      Counter c = new Counter();
      updater.incrementAndGet(c);
      String other;
      try {
        java.util.concurrent.atomic.AtomicIntegerFieldUpdater.newUpdater(Hidden.class, "packageCount");
        other = "permis";
      } catch (RuntimeException e) {  // the IllegalAccessException, wrapped
        other = String.valueOf(e.getCause() == null ? e : e.getCause().getClass().getName());
      }
      return updater.addAndGet(c, 41) + ", champ de paquet d'un autre paquet : " + other;
    });
    check("findVirtual d'une méthode par défaut", () -> {
      MethodHandle stream = MethodHandles.lookup().findVirtual(java.util.AbstractCollection.class, "stream",
          MethodType.methodType(java.util.stream.Stream.class));
      return String.valueOf(((java.util.stream.Stream<?>) stream.invoke(new java.util.ArrayList<>(List.of(1, 2, 3)))).count());
    });
    check("getClasses, componentType, descriptorString", () -> {
      List<String> names = new java.util.ArrayList<>();
      for (Class<?> c : java.util.AbstractMap.class.getClasses()) names.add(c.getSimpleName());
      java.util.Collections.sort(names);
      return names + ", " + int[][].class.componentType().getName() + ", " + String[].class.descriptorString() + " "
          + int.class.descriptorString() + ", drapeaux " + Integer.toHexString(Runnable.class.getModifiers());
    });
  }

  static final class Counter {
    volatile int value;
  }

  // --- invoke-custom, const-method-handle and const-method-type (IndySites, written by
  // gen/IndySitesGen.java, then D8) ----------------------------------------------------------

  static void invokeDynamic() {
    check("invoke-custom, arguments statiques", IndySites::describe);
    check("invoke-custom, cible appelée", () -> IndySites.twice(4) + " puis " + IndySites.twice(5)
        + ", amorce appelée " + Indy.constantBootstraps + " fois");
    check("invoke-custom, amorce à arité variable", IndySites::joined);
    check("invoke-custom, amorce qui rend null", () -> {
      try {
        return "rendu " + IndySites.broken();
      } catch (BootstrapMethodError e) {
        return e.getMessage() + " ; cause " + e.getCause();
      }
    });
    check("const-method-handle, méthode statique", () -> {
      MethodHandle h = IndySites.handle();
      return h.type() + " : " + (int) h.invokeExact(8) + ", nouvel objet " + (h != IndySites.handle());
    });
    check("const-method-type", () -> {
      MethodType t = IndySites.type();
      return t + ", interné " + (t == MethodType.methodType(long.class, int.class, String.class));
    });
    check("const-method-handle, champ statique", () -> {
      MethodHandle h = IndySites.getter();
      return h.type() + " : " + (int) h.invokeExact();
    });
    check("const-method-handle, méthodes d'instance et d'interface", () -> {
      MethodHandle v = IndySites.virtualHandle();
      MethodHandle i = IndySites.interfaceHandle();
      return v.type() + " : " + (int) v.invokeExact("seize") + " ; " + i.type() + " : "
          + (int) i.invokeExact((CharSequence) "abc");
    });
    check("const-method-handle, constructeur", () -> {
      MethodHandle c = IndySites.constructorHandle();
      return c.type() + " : " + (StringBuilder) c.invokeExact("abc");
    });
  }

  // --- Smaller natives: serialization, environment, processes, reflective refusals -------

  /** Serializable without serialVersionUID: the default one covers its static initializer. */
  static final class SerialPoint implements Serializable {
    static final List<String> NAMES = new java.util.ArrayList<>();
    float x = Float.NaN;
    double[] ys = {1.5, Double.NEGATIVE_INFINITY};
  }

  /** The state of `t` once it reaches `want` (at most two seconds later). */
  static String stateOf(Thread t, Thread.State want) throws InterruptedException {
    for (int i = 0; i < 2000 && t.getState() != want; i++) Thread.sleep(1);
    return t.getState().toString();
  }

  static void smallNatives() {
    check("sérialisation de float[] et double[]", () -> {
      ByteArrayOutputStream bytes = new ByteArrayOutputStream();
      try (ObjectOutputStream out = new ObjectOutputStream(bytes)) {
        out.writeObject(new float[] {1.25f, Float.intBitsToFloat(0x7fc00001)});
        out.writeObject(new double[] {-0.0, Math.PI});
      }
      try (ObjectInputStream in = new ObjectInputStream(new ByteArrayInputStream(bytes.toByteArray()))) {
        float[] f = (float[]) in.readObject();
        double[] d = (double[]) in.readObject();
        return f[0] + ", NaN 0x" + Integer.toHexString(Float.floatToRawIntBits(f[1])) + ", " + d[0] + ", " + d[1]
            + " ; " + bytes.size() + " octets";
      }
    });
    check("Throwable sérialisé", () -> {
      IllegalStateException original = new IllegalStateException("état", new IOException("disque"));
      original.addSuppressed(new RuntimeException("supprimée"));
      ByteArrayOutputStream bytes = new ByteArrayOutputStream();
      try (ObjectOutputStream out = new ObjectOutputStream(bytes)) {
        out.writeObject(original);
        out.writeObject(new ClassNotFoundException("absente", new IOException("lecture")));
      }
      try (ObjectInputStream in = new ObjectInputStream(new ByteArrayInputStream(bytes.toByteArray()))) {
        Throwable back = (Throwable) in.readObject();
        Throwable missing = (Throwable) in.readObject();
        return back + ", cause " + back.getCause() + ", supprimées " + Arrays.toString(back.getSuppressed())
            + ", pile intacte " + Arrays.equals(original.getStackTrace(), back.getStackTrace()) + " ; " + missing.getCause();
      }
    });
    check("initCause et setStackTrace", () -> {
      Exception e = new Exception("a");
      e.initCause(null);
      String overwrite;
      try {
        e.initCause(new Error("b"));
        overwrite = "permis";
      } catch (IllegalStateException ise) {
        overwrite = ise.getMessage() + " (cause " + (ise.getCause() == e) + ")";
      }
      Exception self = new Exception();
      String selfCause;
      try {
        self.initCause(self);
        selfCause = "permis";
      } catch (IllegalArgumentException iae) {
        selfCause = iae.getMessage();
      }
      Exception fixed = new Exception("fixe");
      fixed.setStackTrace(new StackTraceElement[] {new StackTraceElement("a.B", "c", "B.java", 7)});
      Exception frozen = new Exception("figée", null, true, false) {};
      frozen.setStackTrace(fixed.getStackTrace());
      return overwrite + " ; " + selfCause + " ; " + Arrays.toString(fixed.getStackTrace()) + " ; figée "
          + frozen.getStackTrace().length + ", pile de création " + e.getStackTrace()[0].getClassName();
    });
    check("printStackTrace(PrintWriter)", () -> {
      java.io.StringWriter text = new java.io.StringWriter();
      Exception e = new Exception("haut", new Error("bas"));
      e.addSuppressed(new RuntimeException("à côté"));
      e.printStackTrace(new java.io.PrintWriter(text, true));
      List<String> kept = new java.util.ArrayList<>();
      for (String line : text.toString().split("\n")) {
        if (!line.startsWith("\tat ") && !line.startsWith("\t\tat ") && !line.trim().startsWith("...")) kept.add(line.trim());
      }
      return String.join(" | ", kept);
    });
    check("serialVersionUID par défaut", () -> String.valueOf(ObjectStreamClass.lookup(SerialPoint.class).getSerialVersionUID()));
    check("System.getenv", () -> System.getenv("ANDROID_ROOT") + ", " + System.getenv().get("ANDROID_DATA")
        + ", PATH présent " + System.getenv().containsKey("PATH"));
    check("ProcessBuilder.start", () -> {
      try {
        new ProcessBuilder("sh", "-c", "true").start();
        return "processus lancé";
      } catch (IOException e) {
        return e.getMessage();
      }
    });
    check("annotation d'un paramètre", () -> {
      Method m = Annotated.class.getDeclaredMethod("pick", Number.class, int.class);
      return m.getParameters()[0].getAnnotation(Note.class).value() + ", second " + m.getParameters()[1].getAnnotation(Note.class);
    });
    check("Thread.getState", () -> {
      Object lock = new Object();
      Thread waiter = new Thread(() -> {
        synchronized (lock) {
          try {
            lock.wait();
          } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
          }
        }
      });
      String created = waiter.getState().toString();
      waiter.start();
      String waiting = stateOf(waiter, Thread.State.WAITING);
      Thread sleeper = new Thread(() -> {
        try {
          Thread.sleep(60_000);
        } catch (InterruptedException e) {
          Thread.currentThread().interrupt();
        }
      });
      sleeper.start();
      String timed = stateOf(sleeper, Thread.State.TIMED_WAITING);
      Thread blocked = new Thread(() -> {
        synchronized (lock) {
          lock.notifyAll();
        }
      });
      String entering;
      synchronized (lock) {
        blocked.start();
        entering = stateOf(blocked, Thread.State.BLOCKED);
      }
      sleeper.interrupt();
      blocked.join();
      waiter.join();
      sleeper.join();
      return created + " " + waiting + " " + timed + " " + entering + " " + waiter.getState();
    });
    check("ThreadGroup", () -> {
      ThreadGroup g = Thread.currentThread().getThreadGroup();
      return g.getName() + " (parent " + g.getParent().getName() + "), nouveau fil dans "
          + new Thread(() -> {}).getThreadGroup().getName();
    });
    check("VarHandle.get par réflexion", () -> {
      VarHandle vh = MethodHandles.arrayElementVarHandle(int[].class);
      try {
        VarHandle.class.getMethod("get", Object[].class).invoke(vh, (Object) new Object[] {new int[1], 0});
        return "appelé";
      } catch (InvocationTargetException e) {
        return String.valueOf(e.getCause());
      }
    });
  }

  // --- BigInteger's native paths (NativeBN: multiply from 50 ints, division from a 40-int
  // divisor, modPow for a modulus of 3 ints or more) -----------------------------------------

  static void bigIntegers() {
    BigInteger a = BigInteger.valueOf(3).pow(1500);
    BigInteger b = BigInteger.valueOf(7).pow(900).add(BigInteger.ONE);
    BigInteger e18 = BigInteger.TEN.pow(18);
    check("BigInteger.multiply", () -> {
      BigInteger p = a.multiply(b);
      return p.bitLength() + " bits, modulo 10^18 : " + p.mod(e18);
    });
    check("BigInteger.divideAndRemainder", () -> {
      BigInteger[] qr = a.multiply(b).add(BigInteger.valueOf(12345)).negate().divideAndRemainder(b);
      return "quotient -3^1500 " + qr[0].equals(a.negate()) + ", reste " + qr[1];
    });
    check("BigInteger.modPow", () -> {
      BigInteger m = BigInteger.ONE.shiftLeft(2203).subtract(BigInteger.ONE);  // Mersenne prime
      return "Fermat " + BigInteger.valueOf(3).modPow(m.subtract(BigInteger.ONE), m) + ", 5^(10^30) modulo 10^18 : "
          + BigInteger.valueOf(5).modPow(BigInteger.TEN.pow(30), m).mod(e18) + ", -2^-1 : "
          + BigInteger.valueOf(-2).modPow(BigInteger.ONE.negate(), BigInteger.TEN.pow(21).add(BigInteger.ONE));
    });
  }

  // --- Threads (sleep, stacks, constructors) ---------------------------------------------

  static String frame(StackTraceElement e) {
    return e.getClassName() + "." + e.getMethodName() + (e.isNativeMethod() ? " (natif)" : "");
  }

  // --- Stack traces: line numbers, StackWalker (StackStreamFactory) ---------------------

  /** The class of the caller of this method's caller (StackWalker.getCallerClass). */
  static Class<?> callerOfCaller() {
    return StackWalker.getInstance(StackWalker.Option.RETAIN_CLASS_REFERENCE).getCallerClass();
  }

  /** The frames of `deep` on the stack once `n` calls deep: walks past the first batches. */
  static long deep(int n) {
    if (n > 0) return deep(n - 1);
    return StackWalker.getInstance().walk(s -> s.filter(f -> f.getMethodName().equals("deep")).count());
  }

  /** Whether Method.invoke's frame is shown with and without SHOW_REFLECT_FRAMES. */
  static String reflectFrames() {
    boolean shown = StackWalker.getInstance(StackWalker.Option.SHOW_REFLECT_FRAMES)
        .walk(s -> s.anyMatch(f -> f.getClassName().equals("java.lang.reflect.Method")));
    boolean hidden = StackWalker.getInstance()
        .walk(s -> s.anyMatch(f -> f.getClassName().equals("java.lang.reflect.Method")));
    return "Method.invoke montré " + shown + ", masqué " + !hidden;
  }

  static void stacks() {
    check("numéros de ligne", () -> {
      StackTraceElement a = new Throwable().getStackTrace()[0];
      StackTraceElement b = new Throwable().getStackTrace()[0];
      StackTraceElement libcore = Thread.currentThread().getStackTrace()[1];
      return a.getFileName() + ", ligne suivante " + (b.getLineNumber() - a.getLineNumber()) + ", positive "
          + (a.getLineNumber() > 0) + " ; " + libcore;
    });
    check("StackWalker", () -> {
      StackWalker walker = StackWalker.getInstance(StackWalker.Option.RETAIN_CLASS_REFERENCE);
      StackWalker.StackFrame top = walker.walk(s -> s.findFirst()).get();
      boolean main = walker.walk(s -> s.anyMatch(
          f -> f.getMethodName().equals("main") && f.getDeclaringClass() == LibcoreProbe.class));
      StackTraceElement element = top.toStackTraceElement();
      return top.getDeclaringClass().getSimpleName() + ", " + top.getFileName() + ", type " + top.getMethodType()
          + " " + top.getDescriptor() + ", ligne positive " + (top.getLineNumber() > 0) + ", bci positif "
          + (top.getByteCodeIndex() >= 0) + ", élément " + element.getFileName() + " même ligne "
          + (element.getLineNumber() == top.getLineNumber()) + ", main présent " + main;
    });
    check("StackWalker, appelant et lots", () -> {
      String noRetain;
      try {
        StackWalker.getInstance().walk(s -> s.findFirst()).get().getDeclaringClass();
        noRetain = "permis";
      } catch (UnsupportedOperationException e) {
        noRetain = "UnsupportedOperationException";
      }
      return "appelant " + callerOfCaller().getSimpleName() + ", " + deep(40) + " cadres de deep, sans "
          + "RETAIN_CLASS_REFERENCE " + noRetain + ", "
          + LibcoreProbe.class.getDeclaredMethod("reflectFrames").invoke(null);
    });
  }

  static void threads() {
    // Java 19 API, reached by reflection (the host sources compile for Java 17).
    check("Thread.sleep(Duration)", () -> {
      long start = System.nanoTime();
      Thread.class.getMethod("sleep", java.time.Duration.class).invoke(null, java.time.Duration.ofMillis(5));
      return "au moins 5 ms : " + (System.nanoTime() - start >= 5_000_000L);
    });
    check("pile du fil courant", () -> {
      StackTraceElement[] stack = Thread.currentThread().getStackTrace();
      boolean main = false;
      for (StackTraceElement e : stack) main |= e.getClassName().equals(LibcoreProbe.class.getName()) && e.getMethodName().equals("main");
      return frame(stack[0]) + ", " + frame(stack[1]) + ", main présent " + main;
    });
    check("pile d'un autre fil", () -> {
      Object lock = new Object();
      Thread waiter = new Thread(() -> {
        synchronized (lock) {
          try {
            lock.wait();
          } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
          }
        }
      }, "attente");
      waiter.start();
      stateOf(waiter, Thread.State.WAITING);
      StackTraceElement[] stack = waiter.getStackTrace();
      Map<Thread, StackTraceElement[]> all = Thread.getAllStackTraces();
      String result = frame(stack[0]) + ", toutes les piles : fil courant " + all.containsKey(Thread.currentThread())
          + ", attente " + (all.get(waiter) != null && all.get(waiter).length == stack.length);
      waiter.interrupt();
      waiter.join();
      return result + ", après la fin " + waiter.getStackTrace().length;
    });
    check("Thread(groupe, cible, nom, pile, héritage)", () -> {
      InheritableThreadLocal<String> local = new InheritableThreadLocal<>();
      local.set("hérité");
      String[] seen = new String[2];
      Thread t = new Thread(null, () -> seen[0] = Thread.currentThread().getName() + " " + local.get(), "fil-5", 0, false);
      t.setPriority(Thread.MAX_PRIORITY);
      t.start();
      t.join();
      Thread child = new Thread(() -> seen[1] = local.get());
      child.start();
      child.join();
      return seen[0] + ", priorité " + t.getPriority() + ", " + t.getState() + ", groupe nul " + (t.getThreadGroup() == null)
          + ", fil ordinaire " + seen[1];
    });
    check("Thread.toString et identifiant", () -> {
      Thread t = new Thread(() -> {}, "nommé");
      long id = t.getId();
      String before = t.toString();
      t.start();
      t.join();
      return before + " puis " + t + ", identifiant stable " + (id == t.getId()) + ", main "
          + Thread.currentThread().getName() + " " + (Thread.currentThread().getId() > 0);
    });
    // Java 21 APIs, reached by reflection: libcore's own constructors and ThreadContainer.
    check("Thread.ofPlatform", () -> {
      Class<?> ofPlatform = Class.forName("java.lang.Thread$Builder$OfPlatform");
      Object builder = Thread.class.getMethod("ofPlatform").invoke(null);
      builder = ofPlatform.getMethod("name", String.class, long.class).invoke(builder, "plate-", 7L);
      builder = ofPlatform.getMethod("daemon", boolean.class).invoke(builder, true);
      builder = ofPlatform.getMethod("priority", int.class).invoke(builder, 3);
      String[] seen = new String[1];
      Thread t = (Thread) ofPlatform.getMethod("unstarted", Runnable.class)
          .invoke(builder, (Runnable) () -> seen[0] = Thread.currentThread().getName());
      String made = t.getName() + " démon " + t.isDaemon() + " priorité " + t.getPriority() + " " + t.getState();
      t.start();
      t.join();
      return made + ", exécuté par " + seen[0] + ", " + t.getState();
    });
    check("Executors.newThreadPerTaskExecutor", () -> {
      java.util.concurrent.ThreadFactory factory = r -> new Thread(r, "par-tâche");
      java.util.concurrent.ExecutorService executor = (java.util.concurrent.ExecutorService) java.util.concurrent.Executors.class
          .getMethod("newThreadPerTaskExecutor", java.util.concurrent.ThreadFactory.class).invoke(null, factory);
      String name = executor.submit(() -> Thread.currentThread().getName()).get();
      executor.shutdown();
      return name + ", terminé " + executor.awaitTermination(10, java.util.concurrent.TimeUnit.SECONDS);
    });
  }

  // --- DEX files in memory (InMemoryDexClassLoader) ----------------------------------------

  // Two command jars of the image, outside the boot class path: one per loader (each
  // InMemoryDexClassLoader defines its own classes), from the heap then from native memory.
  static void dexFilesInMemory() {
    inMemory("abx.jar", "com.android.commands.abx.Abx", false);
    inMemory("appwidget.jar", "com.android.commands.appwidget.AppWidget", true);
  }

  static void inMemory(String jar, String className, boolean direct) {
    check("InMemoryDexClassLoader, tampon " + (direct ? "direct" : "du tas"), () -> {
      byte[] dex;
      try (ZipFile zip = new ZipFile("/system/framework/" + jar)) {
        ZipEntry entry = zip.getEntry("classes.dex");
        dex = zip.getInputStream(entry).readAllBytes();
      }
      ByteBuffer buffer = direct ? ByteBuffer.allocateDirect(dex.length + 8) : ByteBuffer.allocate(dex.length + 8);
      buffer.position(8);  // the DEX starts at the buffer's position, not at 0
      buffer.put(dex).flip().position(8);
      ClassLoader loader = (ClassLoader) Class.forName("dalvik.system.InMemoryDexClassLoader")
          .getConstructor(ByteBuffer.class, ClassLoader.class).newInstance(buffer, String.class.getClassLoader());
      Class<?> c = loader.loadClass(className);
      return c.getSimpleName() + " par " + c.getClassLoader().getClass().getSimpleName() + ", même chargeur "
          + (c.getClassLoader() == loader) + ", main " + Arrays.toString(c.getMethod("main", String[].class).getParameterTypes());
    });
  }

  // --- Virtual threads: off in Android 17 (fixed flag virtual_thread_impl_v1) ----------------

  static void virtualThreads() {
    check("fils virtuels d'Android 17", () -> {
      Object flag = Class.forName("com.android.art.flags.Flags").getMethod("virtualThreadImplV1").invoke(null);
      Object supported = Class.forName("jdk.internal.vm.ContinuationSupport").getMethod("isSupported").invoke(null);
      String start = tried(() -> {
        Thread t = (Thread) Thread.class.getMethod("startVirtualThread", Runnable.class).invoke(null, (Runnable) () -> {});
        return t.getClass().getSimpleName();
      });
      java.lang.reflect.Method park = Thread.class.getDeclaredMethod("parkVirtualInternal",
          Class.forName("dalvik.system.VirtualThreadContext"), Class.forName("dalvik.system.VirtualThreadParkedStates"),
          Class.forName("dalvik.system.VirtualThreadParkingError"));
      park.setAccessible(true);
      String parked = tried(() -> String.valueOf(park.invoke(null, null, null, null)));
      return "virtualThreadImplV1 " + flag + ", continuations " + supported + ", startVirtualThread : " + start
          + ", parkVirtualInternal : " + parked;
    });
    check("setCurrentThreadNative", () -> {
      Thread carrier = Thread.currentThread();
      Thread other = new Thread("autre");
      java.lang.reflect.Method set = Thread.class.getDeclaredMethod("setCurrentThreadNative", Thread.class);
      java.lang.reflect.Method carrierOf = Thread.class.getDeclaredMethod("currentCarrierThread");
      set.setAccessible(true);
      carrierOf.setAccessible(true);
      set.invoke(null, other);
      boolean swapped = Thread.currentThread() == other;
      boolean sameCarrier = carrierOf.invoke(null) == carrier;
      set.invoke(null, carrier);
      return "courant remplacé " + swapped + ", porteur inchangé " + sameCarrier + ", rendu " + (Thread.currentThread() == carrier);
    });
  }

  // --- FIFOs: mkfifo, then readers and writers of the node waiting for each other --------------

  static void fifos() {
    check("mkfifo", () -> {
      File f = scratch("aa-fifo");
      f.delete();
      Os.mkfifo(f.getPath(), 0600);
      String kind = "existe " + f.exists() + ", fichier ordinaire " + f.isFile();
      String alone = tried(() -> {
        Os.close(Os.open(f.getPath(), OsConstants.O_WRONLY | OsConstants.O_NONBLOCK, 0));
        return "ouvert";
      });
      Thread writer = new Thread(() -> {
        try (java.io.FileOutputStream out = new java.io.FileOutputStream(f)) {  // waits for the reader
          out.write("bonjour ".getBytes(StandardCharsets.UTF_8));
          out.write("par le tube".getBytes(StandardCharsets.UTF_8));
        } catch (java.io.IOException e) {
          throw new java.io.UncheckedIOException(e);
        }
      }, "écrivain");
      writer.start();
      String read;
      try (java.io.FileInputStream in = new java.io.FileInputStream(f)) {  // waits for the writer
        read = new String(in.readAllBytes(), StandardCharsets.UTF_8);  // ends when the writer closes
      }
      writer.join();
      boolean removed = f.delete();
      return kind + ", écrivain non bloquant sans lecteur : " + alone + ", lu « " + read + " », supprimé " + removed;
    });
  }

  // --- WatchService on inotify (sun.nio.fs.LinuxWatchService over the Vfs) -------------------

  static String drain(java.nio.file.WatchService watcher) throws InterruptedException {
    StringBuilder out = new StringBuilder();
    java.nio.file.WatchKey key;
    while ((key = watcher.poll(1, java.util.concurrent.TimeUnit.SECONDS)) != null) {
      for (java.nio.file.WatchEvent<?> e : key.pollEvents()) {
        if (out.length() > 0) out.append(", ");
        out.append(e.kind().name()).append(' ').append(e.context());
        if (e.count() > 1) out.append(" x").append(e.count());
      }
      key.reset();
    }
    return out.toString();
  }

  static void watchService() {
    check("WatchService", () -> {
      java.nio.file.Path dir = scratch("aa-watch").toPath();
      if (java.nio.file.Files.exists(dir)) {
        try (java.util.stream.Stream<java.nio.file.Path> old = java.nio.file.Files.list(dir)) {
          for (java.nio.file.Path p : (Iterable<java.nio.file.Path>) old::iterator) java.nio.file.Files.delete(p);
        }
      } else {
        java.nio.file.Files.createDirectory(dir);
      }
      try (java.nio.file.WatchService watcher = dir.getFileSystem().newWatchService()) {
        java.nio.file.WatchKey key = dir.register(watcher, java.nio.file.StandardWatchEventKinds.ENTRY_CREATE,
            java.nio.file.StandardWatchEventKinds.ENTRY_DELETE, java.nio.file.StandardWatchEventKinds.ENTRY_MODIFY);
        java.nio.file.Files.write(dir.resolve("a.txt"), "x".getBytes(StandardCharsets.UTF_8));
        java.nio.file.Files.move(dir.resolve("a.txt"), dir.resolve("b.txt"));
        java.nio.file.Files.delete(dir.resolve("b.txt"));
        String files = drain(watcher);
        java.nio.file.Path sub = java.nio.file.Files.createDirectory(dir.resolve("sous"));
        java.nio.file.WatchKey subKey = sub.register(watcher, java.nio.file.StandardWatchEventKinds.ENTRY_CREATE);
        java.nio.file.Files.delete(sub);
        String dirs = drain(watcher);
        return watcher.getClass().getSimpleName() + " : " + files + " ; " + dirs + " ; clé du sous-répertoire valide "
            + subKey.isValid() + ", clé du répertoire valide " + key.isValid();
      }
    });
  }

  // --- SAX on Expat (org.apache.harmony.xml.ExpatReader, the natives of ExpatParser) -------

  static final class SaxLog extends org.xml.sax.ext.DefaultHandler2 {
    final StringBuilder out = new StringBuilder();
    org.xml.sax.Attributes kept;

    void add(String s) {
      if (out.length() > 0) out.append(' ');
      out.append(s);
    }

    @Override public void startPrefixMapping(String prefix, String uri) { add("ns(" + prefix + "=" + uri + ")"); }
    @Override public void startElement(String uri, String local, String qName, org.xml.sax.Attributes a)
        throws org.xml.sax.SAXException {
      if (local.equals("refus")) throw new org.xml.sax.SAXException("refusé par le gestionnaire");
      StringBuilder attrs = new StringBuilder();
      for (int i = 0; i < a.getLength(); i++) {
        attrs.append(i == 0 ? "" : ",").append('{').append(a.getURI(i)).append('}').append(a.getLocalName(i))
            .append('/').append(a.getQName(i)).append('=').append(a.getValue(i));
      }
      add("<{" + uri + "}" + local + "/" + qName + (attrs.length() > 0 ? " " + attrs : "") + ">");
      if (local.equals("racine")) {
        add("attr b:attr=" + a.getValue("b:attr") + " {urn:b}attr=" + a.getValue("urn:b", "attr") + " index simple="
            + a.getIndex("simple") + " absent=" + a.getIndex("absent"));
        kept = new org.xml.sax.helpers.AttributesImpl(a);
      }
    }
    @Override public void endElement(String uri, String local, String qName) { add("</" + qName + ">"); }
    @Override public void characters(char[] ch, int start, int length) {
      String t = new String(ch, start, length).trim();
      if (!t.isEmpty()) add("texte[" + t + "]");
    }
    @Override public void processingInstruction(String target, String data) { add("pi(" + target + "," + data + ")"); }
    @Override public void comment(char[] ch, int start, int length) { add("commentaire[" + new String(ch, start, length).trim() + "]"); }
    @Override public void startCDATA() { add("cdata("); }
    @Override public void endCDATA() { add(")"); }
    @Override public void startDTD(String name, String publicId, String systemId) { add("dtd(" + name + ")"); }
    @Override public org.xml.sax.InputSource resolveEntity(String name, String publicId, String baseURI, String systemId) {
      add("résout(" + systemId + ")");
      return new org.xml.sax.InputSource(new java.io.StringReader("<ext a=\"1\">externe</ext>"));
    }
  }

  static String sax(String xml, SaxLog log) throws Exception {
    javax.xml.parsers.SAXParserFactory factory = javax.xml.parsers.SAXParserFactory.newInstance();
    factory.setNamespaceAware(true);
    javax.xml.parsers.SAXParser parser = factory.newSAXParser();
    parser.setProperty("http://xml.org/sax/properties/lexical-handler", log);
    try {
      parser.parse(new java.io.ByteArrayInputStream(xml.getBytes(StandardCharsets.UTF_8)), log);
      return parser.getXMLReader().getClass().getSimpleName() + " : " + log.out;
    } catch (org.xml.sax.SAXParseException e) {
      return "SAXParseException « " + e.getMessage() + " » ligne " + e.getLineNumber() + " colonne " + e.getColumnNumber();
    } catch (org.xml.sax.SAXException e) {
      return "SAXException « " + e.getMessage() + " » après " + log.out;
    }
  }

  static void expat() {
    check("SAX sur Expat", () -> sax("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        + "<!DOCTYPE racine [ <!ENTITY salut \"bonjour\"> <!ENTITY ext SYSTEM \"ext.xml\"> ]>\n"
        + "<?cible données?>\n"
        + "<racine xmlns=\"urn:a\" xmlns:b=\"urn:b\" b:attr=\"v1\" simple=\"v2\">\n"
        + "  <!-- note -->\n"
        + "  <b:enfant>&salut; é \ud834\udd1e</b:enfant>\n"
        + "  <![CDATA[<brut>]]>\n"
        + "  &ext;\n"
        + "</racine>\n", new SaxLog()));
    check("SAX, attributs gardés", () -> {
      SaxLog log = new SaxLog();
      sax("<racine xmlns:b=\"urn:b\" b:attr=\"v1\" simple=\"v2\"/>", log);
      return log.kept.getLength() + " : " + log.kept.getQName(0) + "=" + log.kept.getValue(0) + ", "
          + log.kept.getQName(1) + "=" + log.kept.getValue(1);
    });
    check("SAX, XML mal formé", () -> sax("<a>\n  <b></a>", new SaxLog()));
    check("SAX, exception du gestionnaire", () -> sax("<a><b/><refus/><c/></a>", new SaxLog()));
  }

  // --- Finalizers: FinalizerReference.add at allocation, the FinalizerDaemon after a collection -

  static final class Finalizable {
    static final int COUNT = 20;
    // The collector is conservative: a stale word on a stack may keep one of them alive, so the
    // check asks for most of them, never for all.
    static final int ENOUGH = 17;  // so at least one of the four throwing finalizers ran
    static final java.util.Set<Integer> finalized = java.util.Collections.synchronizedSet(new java.util.HashSet<>());
    static volatile Finalizable resurrected;  // the first one finalized brings itself back
    static volatile String thread;
    final int id;
    final Object child;

    Finalizable(int id) {
      this.id = id;
      this.child = new StringBuilder("enfant ").append(id);
    }

    @Override
    protected void finalize() {
      thread = Thread.currentThread().getName();
      synchronized (Finalizable.class) {
        if (resurrected == null) resurrected = this;
      }
      finalized.add(id);
      if (id % 5 == 1) throw new IllegalStateException("finaliseur qui échoue");  // logged, the daemon goes on
    }
  }

  // In a frame of its own: once it returns, only conservative residues can still reach them.
  static java.lang.ref.WeakReference<?>[] makeFinalizables() {
    java.lang.ref.WeakReference<?>[] weak = new java.lang.ref.WeakReference<?>[Finalizable.COUNT];
    for (int i = 0; i < Finalizable.COUNT; i++) weak[i] = new java.lang.ref.WeakReference<>(new Finalizable(i));
    return weak;
  }

  static long scrub(int depth) {
    long[] filler = new long[16];
    return depth == 0 ? filler.length : scrub(depth - 1) + filler.length;
  }

  static void finalizers() {
    check("finaliseurs", () -> {
      java.lang.ref.WeakReference<?>[] weak = makeFinalizables();
      scrub(64);
      for (int i = 0; i < 10 && Finalizable.finalized.size() < Finalizable.COUNT; i++) {
        System.gc();
        Thread.sleep(200);
      }
      int done;
      boolean cleared = true;
      boolean thrown = false;
      synchronized (Finalizable.finalized) {
        done = Finalizable.finalized.size();
        for (int id : Finalizable.finalized) {
          cleared &= weak[id].get() == null;
          thrown |= id % 5 == 1;
        }
      }
      Finalizable back = Finalizable.resurrected;
      return "au moins " + Finalizable.ENOUGH + " sur " + Finalizable.COUNT + " exécutés " + (done >= Finalizable.ENOUGH)
          + ", fil " + Finalizable.thread + ", références faibles des finalisés effacées " + cleared
          + ", finaliseurs qui lèvent une exception passés " + thrown + ", ressuscité avec son enfant "
          + (back != null && back.child.toString().equals("enfant " + back.id));
    });
  }

  // --- chmod and the owner's write bit; ART refuses a dex file the application can write ---

  // The result, or the exception's class and message (ErrnoException names the errno).
  static String tried(Check c) {
    try {
      return c.run();
    } catch (Throwable t) {
      if (t instanceof java.lang.reflect.InvocationTargetException) t = t.getCause();
      return t.getClass().getSimpleName() + " (" + t.getMessage() + ")";
    }
  }

  static void permissions() {
    check("setReadOnly, chmod, unlink", () -> {
      File f = scratch("aa-chmod.txt");
      f.delete();
      java.nio.file.Files.write(f.toPath(), "x".getBytes(StandardCharsets.UTF_8));
      boolean before = f.canWrite();
      boolean set = f.setReadOnly();
      boolean after = f.canWrite();
      String write = tried(() -> { new java.io.FileOutputStream(f, true).close(); return "permise"; });
      Os.chmod(f.getPath(), 0644);
      boolean restored = f.canWrite();
      Os.chmod(f.getPath(), 0444);
      String access = tried(() -> String.valueOf(Os.access(f.getPath(), OsConstants.W_OK)));
      boolean removed = f.delete() && !f.exists();
      return "inscriptible " + before + ", setReadOnly " + set + " puis " + after + ", écriture "
          + write + ", chmod 644 " + restored + ", access(W_OK) " + access + ", supprimé en lecture seule " + removed;
    });
    check("DexClassLoader, DEX inscriptible", () -> {
      File dex = scratch("aa-dcl.dex");
      dex.setWritable(true);
      dex.delete();
      try (ZipFile zip = new ZipFile("/system/framework/abx.jar")) {
        java.nio.file.Files.write(dex.toPath(), zip.getInputStream(zip.getEntry("classes.dex")).readAllBytes());
      }
      java.lang.reflect.Constructor<?> dcl = Class.forName("dalvik.system.DexClassLoader")
          .getConstructor(String.class, String.class, String.class, ClassLoader.class);
      ClassLoader parent = String.class.getClassLoader();
      String writable = tried(() -> ((ClassLoader) dcl.newInstance(dex.getPath(), null, null, parent))
          .loadClass("com.android.commands.abx.Abx").getSimpleName());
      dex.setReadOnly();
      Class<?> c = ((ClassLoader) dcl.newInstance(dex.getPath(), null, null, parent)).loadClass("com.android.commands.abx.Abx");
      dex.delete();
      return "inscriptible : " + writable + " ; lecture seule : " + c.getSimpleName();
    });
    // The DEX files' loaders take a name with slashes, as Chromium's native code gives it; Class.forName does not.
    check("loadClass, nom avec des barres", () -> {
      ClassLoader path = (ClassLoader) Class.forName("dalvik.system.PathClassLoader")
          .getConstructor(String.class, ClassLoader.class).newInstance("/system/framework/abx.jar", String.class.getClassLoader());
      ClassLoader child = new ClassLoader(path) {};
      Class<?> c = child.loadClass("com/android/commands/abx/Abx");
      return c.getName() + ", la même " + (c == path.loadClass("com.android.commands.abx.Abx"))
          + ", " + child.loadClass("java/lang/String").getName()
          + " ; absente : " + tried(() -> child.loadClass("com/android/commands/abx/Absente").getName())
          + " ; forName : " + tried(() -> Class.forName("com/android/commands/abx/Abx", false, path).getName());
    });
    // An aligned int around the last bytes of an array: protobuf writes a byte that way.
    check("Unsafe, mot au bout d'un tableau", () -> {
      Class<?> type = Class.forName("sun.misc.Unsafe");
      java.lang.reflect.Field field = type.getDeclaredField("theUnsafe");
      field.setAccessible(true);
      Object unsafe = field.get(null);
      byte[] b = {1, 2, 3, 4, 5};
      long at = (int) type.getMethod("arrayBaseOffset", Class.class).invoke(unsafe, byte[].class) + 4L;
      int read = (int) type.getMethod("getInt", Object.class, long.class).invoke(unsafe, b, at);
      type.getMethod("putInt", Object.class, long.class, int.class).invoke(unsafe, b, at, (read & ~0xff) | 9);
      return "octet lu " + (read & 0xff) + ", tableau " + Arrays.toString(b);
    });
  }

  // --- Character and locales outside ASCII (ICU data of the i18n module) -------------------

  static void unicode() {
    check("Character hors ASCII", () -> Character.isLetter('é') + " " + Character.isDigit('\u0663') + " "
        + Character.getNumericValue('\u216B') + " " + Character.getNumericValue('\u00BD') + " " + Character.isMirrored('\u00AB')
        + " " + Character.isIdeographic('\u4E2D') + " " + Character.isTitleCase('\u01C5') + " "
        + (int) Character.toTitleCase('\u01C6') + " " + Character.isUnicodeIdentifierStart('\u2115') + " "
        + Character.isSpaceChar('\u3000') + " " + Character.getType('\u20AC'));
    check("noms de caractères", () -> Character.getName(0) + " ; " + Character.getName('é') + " ; "
        + Character.codePointOf("GREEK SMALL LETTER ALPHA"));
    check("casse selon la langue", () -> "i".toUpperCase(new Locale("tr")) + " " + "\u0130".toLowerCase(new Locale("tr")).length()
        + " " + "ΟΔΟΣ".toLowerCase(Locale.ROOT) + " " + "straße".toUpperCase(Locale.ROOT));
    check("noms de locales", () -> Locale.FRANCE.getDisplayCountry(Locale.GERMAN) + " ; "
        + Locale.FRANCE.getDisplayLanguage(Locale.JAPANESE) + " ; " + Locale.forLanguageTag("zh-Hant-TW").getDisplayScript(Locale.ENGLISH)
        + " ; " + Locale.FRANCE.getISO3Country() + " " + Locale.FRANCE.getISO3Language());
    check("listes de locales", () -> "pays " + Locale.getISOCountries().length + ", langues " + Locale.getISOLanguages().length
        + ", locales " + (Locale.getAvailableLocales().length > 100));
    check("versions ICU (propriétés / ICU4J)", () -> {
      Object icu = Class.forName("android.icu.util.VersionInfo").getField("ICU_VERSION").get(null);
      Object unicode = Class.forName("android.icu.lang.UCharacter").getMethod("getUnicodeVersion").invoke(null);
      Object cldr = Class.forName("android.icu.util.LocaleData").getMethod("getCLDRVersion").invoke(null);
      return System.getProperty("android.icu.library.version") + " / " + icu + ", Unicode "
          + System.getProperty("android.icu.unicode.version") + " / " + unicode + ", CLDR "
          + System.getProperty("android.icu.cldr.version") + " / " + cldr;
    });
    // ICU has no short French names for Europe/Paris: Android 17's
    // TimeZoneNames.ZoneStringsCache.addOffsetStrings fills them with GMT offsets taken at the
    // current time (android.icu.util.TimeZone.getOffset(now, false, offsets)), so the short
    // daylight name is GMT+01:00 in winter and GMT+02:00 in summer, on a phone too. The check
    // prints the ICU names and compares the short ones with the offsets of the moment.
    check("noms de fuseaux", () -> {
      for (String[] row : java.text.DateFormatSymbols.getInstance(Locale.FRANCE).getZoneStrings()) {
        if (!row[0].equals("Europe/Paris")) continue;
        TimeZone paris = TimeZone.getTimeZone("Europe/Paris");
        long now = System.currentTimeMillis();
        int raw = paris.getRawOffset();
        int daylight = paris.inDaylightTime(new java.util.Date(now)) ? paris.getDSTSavings() : 0;
        return "[" + row[0] + ", " + row[1] + ", " + row[3] + "], courts selon le décalage du moment : "
            + (row[2].equals(gmtOffset(raw)) && row[4].equals(gmtOffset(raw + daylight)));
      }
      return "Europe/Paris absent";
    });
  }

  // --- Time zones (tzdata of the image, read by the i18n module's Memory) -----------------

  // The format of java.util.TimeZone.createGmtOffsetString(true, true, offsetMillis).
  static String gmtOffset(int offsetMillis) {
    char sign = offsetMillis < 0 ? '-' : '+';
    int minutes = Math.abs(offsetMillis) / 60000;
    return String.format(Locale.ROOT, "GMT%c%02d:%02d", sign, minutes / 60, minutes % 60);
  }

  static void timeZones() {
    check("TimeZone Europe/Paris", () -> {
      TimeZone paris = TimeZone.getTimeZone("Europe/Paris");
      long winter = Instant.parse("2026-01-15T12:00:00Z").toEpochMilli();
      long summer = Instant.parse("2026-07-15T12:00:00Z").toEpochMilli();
      return "hiver " + paris.getOffset(winter) / 3600000 + " h, été " + paris.getOffset(summer) / 3600000
          + " h, heure d'été " + paris.useDaylightTime();
    });
    check("java.time America/New_York", () -> {
      ZonedDateTime t = Instant.parse("2026-03-08T06:30:00Z").atZone(ZoneId.of("America/New_York"));
      ZonedDateTime later = t.plusHours(1);
      DateTimeFormatter f = DateTimeFormatter.ofPattern("yyyy-MM-dd HH:mm xxx");
      return t.format(f) + " puis " + later.format(f);
    });
    check("zone inconnue", () -> TimeZone.getTimeZone("Mars/Olympus").getID());
  }

  // --- Remaining POSIX calls ---------------------------------------------------------------

  static void posix() {
    check("dup, dup2, fcntl, ioctl", () -> {
      File f = scratch("aa-posix.bin");
      FileDescriptor fd = Os.open(f.getPath(), OsConstants.O_RDWR | OsConstants.O_CREAT | OsConstants.O_TRUNC, 0600);
      try {
        Os.writev(fd, new Object[] {"0123456789".getBytes(StandardCharsets.UTF_8)}, new int[] {0}, new int[] {10});
        Os.lseek(fd, 3, OsConstants.SEEK_SET);
        FileDescriptor copy = Os.dup(fd);
        int available = Os.ioctlInt(copy, OsConstants.FIONREAD);
        int cloexec = Os.fcntlInt(copy, OsConstants.F_GETFD, 0) & OsConstants.FD_CLOEXEC;
        Os.close(copy);
        return "FIONREAD " + available + ", FD_CLOEXEC de la copie " + (cloexec != 0);
      } finally {
        Os.close(fd);
      }
    });
    check("getpgid, umask", () -> {
      boolean group = Os.getpgid(0) > 0;
      int old = Os.umask(022);
      int back = Os.umask(old);
      return "groupe " + group + ", umask rendu " + Integer.toOctalString(back);
    });
    // This application (hello-dex) lacks android.permission.INTERNET: Android keeps it out of
    // the inet group, so Internet sockets and name lookups are refused.
    check("socket sans la permission INTERNET", () -> {
      try {
        Os.close(Os.socket(OsConstants.AF_INET, OsConstants.SOCK_STREAM, 0));
        return "créé";
      } catch (android.system.ErrnoException e) {
        return e.getMessage();
      }
    });
    check("nom sans la permission INTERNET", () -> {
      try {
        return String.valueOf(java.net.InetAddress.getByName("localhost"));
      } catch (SecurityException e) {
        return e.getClass().getSimpleName() + ": " + e.getMessage() + " (cause " + e.getCause().getMessage() + ")";
      }
    });
    // bionic's users: the AID table, then the applications' names (u<user>_a<n>, u<user>_<platform id>).
    check("utilisateurs de bionic", () -> {
      android.system.StructPasswd self = Os.getpwuid(Os.getuid());
      android.system.StructPasswd other = Os.getpwnam("u1_system");
      String missing;
      try {
        Os.getpwnam("u0_system");  // a platform id is no application of user 0
        missing = "trouvé";
      } catch (android.system.ErrnoException e) {
        missing = e.getMessage();
      }
      return self.pw_name + " " + self.pw_dir + " " + self.pw_shell + ", root " + Os.getpwnam("root").pw_uid + ", "
          + other.pw_name + " " + other.pw_uid + " " + other.pw_dir + ", u10_a7 " + Os.getpwnam("u10_a7").pw_uid + ", "
          + missing;
    });
    check("limites et identité", () -> {
      android.system.StructRlimit files = Os.getrlimit(OsConstants.RLIMIT_NOFILE);
      Os.setuid(Os.getuid());
      String root;
      try {
        Os.setuid(0);
        root = "root";
      } catch (android.system.ErrnoException e) {
        root = e.getMessage();
      }
      android.system.StructCapUserData[] caps = Os.capget(new android.system.StructCapUserHeader(0x20080522, 0));
      android.system.StructCapUserHeader old = new android.system.StructCapUserHeader(1, 0);
      String version;
      try {
        Os.capget(old);
        version = "accepté";
      } catch (android.system.ErrnoException e) {
        version = e.getMessage() + " puis 0x" + Integer.toHexString(old.version);
      }
      String child;
      try {
        Os.waitpid(-1, new android.system.Int32Ref(0), 0);
        child = "enfant";
      } catch (android.system.ErrnoException e) {
        child = e.getMessage();
      }
      return "nofile " + files.rlim_cur + "/" + files.rlim_max + ", setuid(0) " + root + ", capacités " + caps.length + " mots à "
          + caps[0].effective + ", version inconnue " + version + ", waitpid " + child;
    });
    check("strsignal", () -> Os.strsignal(11) + " / " + Os.strsignal(31) + " / " + Os.strsignal(45) + " / " + Os.strsignal(99));
    check("memfd, mmap, mincore, sendfile", () -> {
      FileDescriptor memfd = Os.memfd_create("aa", 0);
      byte[] text = "anyandroid".getBytes(StandardCharsets.US_ASCII);
      Os.write(memfd, text, 0, text.length);
      long address = Os.mmap(0, 4096, OsConstants.PROT_READ, OsConstants.MAP_SHARED, memfd, 0);
      byte[] vector = new byte[1];
      Os.mincore(address, 4096, vector);
      Os.msync(address, 4096, OsConstants.MS_SYNC);
      Os.munmap(address, 4096);
      FileDescriptor[] pipe = Os.pipe2(0);
      android.system.Int64Ref offset = new android.system.Int64Ref(3);
      long sent = Os.sendfile(pipe[1], memfd, offset, 4);
      byte[] in = new byte[8];
      int got = Os.read(pipe[0], in, 0, in.length);
      Os.close(pipe[0]);
      Os.close(pipe[1]);
      Os.close(memfd);
      int closed = Os.readNoThrow(memfd, in, 0, 1);  // -EBADF instead of an exception
      return "résident " + vector[0] + ", sendfile " + sent + " octets : " + new String(in, 0, got, StandardCharsets.US_ASCII)
          + ", décalage " + offset.value + ", readNoThrow fermé " + closed;
    });
    // NIO.2 with the capabilities of Android 17 (openat, futimes): a SecureDirectoryStream, owners
    // and groups from bionic's databases, links refused in the sandbox, copies and mappings.
    check("NIO.2 de sun.nio.fs", () -> {
      java.nio.file.Path dir = java.nio.file.Files.createTempDirectory("nio2");
      java.nio.file.Path a = java.nio.file.Files.write(dir.resolve("a.txt"), "contenu".getBytes(StandardCharsets.US_ASCII));
      java.nio.file.Files.setLastModifiedTime(a, java.nio.file.attribute.FileTime.fromMillis(1_700_000_000_000L));
      long modified = java.nio.file.Files.getLastModifiedTime(a).toMillis();
      String owner = java.nio.file.Files.getOwner(a).getName();
      String group = java.nio.file.Files.readAttributes(a, java.nio.file.attribute.PosixFileAttributes.class).group().getName();
      String link;
      try {
        java.nio.file.Files.createLink(dir.resolve("b.txt"), a);
        link = "créé";
      } catch (java.nio.file.FileSystemException e) {
        link = e.getClass().getSimpleName() + " " + e.getReason();
      }
      java.nio.file.Path copy = java.nio.file.Files.copy(a, dir.resolve("c.txt"));
      String copied = new String(java.nio.file.Files.readAllBytes(copy), StandardCharsets.US_ASCII);
      String secure;
      int deleted = 0;
      try (java.nio.file.DirectoryStream<java.nio.file.Path> ds = java.nio.file.Files.newDirectoryStream(dir)) {
        secure = String.valueOf(ds instanceof java.nio.file.SecureDirectoryStream);
        if (ds instanceof java.nio.file.SecureDirectoryStream) {
          java.nio.file.SecureDirectoryStream<java.nio.file.Path> sds = (java.nio.file.SecureDirectoryStream<java.nio.file.Path>) ds;
          sds.deleteFile(java.nio.file.Paths.get("c.txt"));
          deleted++;
        }
      }
      java.nio.file.Files.delete(a);
      java.nio.file.Files.delete(dir);
      return "mtime " + modified + ", propriétaire " + owner + ", groupe " + group + ", lien " + link + ", copie " + copied
          + ", flux sûr " + secure + ", supprimé par lui " + deleted;
    });
    // Android 17's SELinux policy lets applications create symbolic links in
    // their data (app_data_file:lnk_file), unlike hard links.
    check("liens symboliques", () -> {
      File dir = scratch("liens");
      dir.mkdirs();
      java.nio.file.Path target = java.nio.file.Files.write(new File(dir, "cible.txt").toPath(),
          "contenu".getBytes(StandardCharsets.US_ASCII));
      java.nio.file.Path link = java.nio.file.Files.createSymbolicLink(dir.toPath().resolve("lien"),
          java.nio.file.Paths.get("cible.txt"));
      String read = new String(java.nio.file.Files.readAllBytes(link), StandardCharsets.US_ASCII);
      int mode = (Integer) java.nio.file.Files.getAttribute(link, "unix:mode", java.nio.file.LinkOption.NOFOLLOW_LINKS);
      String to = java.nio.file.Files.readSymbolicLink(link).toString();
      Os.symlink(dir.getPath() + "/absente", dir.getPath() + "/pendant");
      String dangling = Os.readlink(dir.getPath() + "/pendant");
      boolean exists = new File(dir, "pendant").exists();
      String again;
      try {
        Os.symlink("x", dir.getPath() + "/lien");
        again = "recréé";
      } catch (android.system.ErrnoException e) {
        again = e.getMessage();
      }
      String canonical = new File(dir, "lien").getCanonicalFile().getName();
      boolean removed = new File(dir, "lien").delete() && new File(dir, "pendant").delete();
      boolean kept = java.nio.file.Files.exists(target);
      java.nio.file.Files.delete(target);
      dir.delete();
      return read + " par le lien, S_ISLNK " + OsConstants.S_ISLNK(mode) + " vers " + to + ", pendant vers "
          + dangling.substring(dangling.lastIndexOf('/') + 1) + " existe " + exists + ", " + again + ", canonique "
          + canonical + ", liens supprimés " + removed + ", cible gardée " + kept;
    });
    check("transferTo et MappedByteBuffer", () -> {
      File src = scratch("transfert.bin");
      File dst = scratch("transfert.copie");
      java.nio.file.Files.write(src.toPath(), "0123456789".getBytes(StandardCharsets.US_ASCII));
      long moved;
      try (FileChannel in = FileChannel.open(src.toPath(), StandardOpenOption.READ);
           FileChannel out = FileChannel.open(dst.toPath(), StandardOpenOption.CREATE, StandardOpenOption.WRITE,
               StandardOpenOption.TRUNCATE_EXISTING)) {
        moved = in.transferTo(2, 5, out);
      }
      String mapped;
      try (FileChannel ch = FileChannel.open(src.toPath(), StandardOpenOption.READ)) {
        java.nio.MappedByteBuffer m = ch.map(FileChannel.MapMode.READ_ONLY, 0, 10);
        m.load();
        mapped = m.isLoaded() + " " + (char) m.get(9);
      }
      String copied = new String(java.nio.file.Files.readAllBytes(dst.toPath()), StandardCharsets.US_ASCII);
      src.delete();
      dst.delete();
      return moved + " octets transférés : " + copied + ", mappé chargé " + mapped;
    });
    check("VMDebug", () -> {
      Class<?> vmDebug = Class.forName("dalvik.system.VMDebug");
      Object[] keep = {new CountedMarker(), new CountedMarker(), new CountedMarker()};
      long count = (Long) vmDebug.getMethod("countInstancesOfClass", Class.class, boolean.class).invoke(null, CountedMarker.class, false);
      Map<?, ?> stats = (Map<?, ?>) vmDebug.getMethod("getRuntimeStats").invoke(null);
      String attach;
      try {
        vmDebug.getMethod("attachAgent", String.class, ClassLoader.class).invoke(null, "agent.so", null);
        attach = "attaché";
      } catch (InvocationTargetException e) {
        attach = e.getCause().getClass().getSimpleName() + ": " + e.getCause().getMessage();
      }
      return keep.length + " marqueurs comptés " + count + ", statistiques " + stats.size() + ", gc-count "
          + (stats.get("art.gc.gc-count") != null) + ", agent " + attach;
    });
    // Android 17: OsConstantsHolder.initConstants fills these from bionic's headers.
    check("OsConstantsHolder et sysconf", () -> "AI_ADDRCONFIG 0x" + Integer.toHexString(OsConstants.AI_ADDRCONFIG)
        + ", EAI_NONAME " + OsConstants.EAI_NONAME + ", SIGRTMIN " + OsConstants.SIGRTMIN
        + ", O_NOFOLLOW 0" + Integer.toOctalString(OsConstants.O_NOFOLLOW)
        + ", sysconf(_SC_PAGESIZE = 0x" + Integer.toHexString(OsConstants._SC_PAGESIZE) + ") " + Os.sysconf(OsConstants._SC_PAGESIZE));
  }

  // --- AF_UNIX (no INTERNET permission needed) --------------------------------------------

  static String sunPath(java.net.SocketAddress address) {
    byte[] path = ((android.system.UnixSocketAddress) address).getSunPath();
    StringBuilder out = new StringBuilder("«");
    for (byte b : path) out.append(b == 0 ? "\\0" : String.valueOf((char) b));
    return out.append("»").toString();
  }

  static String receive(FileDescriptor fd, int size) throws Exception {
    byte[] buf = new byte[size];
    int n = Os.read(fd, buf, 0, size);
    return new String(buf, 0, Math.max(n, 0), StandardCharsets.US_ASCII);
  }

  static void send(FileDescriptor fd, String text) throws Exception {
    byte[] b = text.getBytes(StandardCharsets.US_ASCII);
    Os.write(fd, b, 0, b.length);
  }

  static String errno(Check c) {
    try {
      c.run();
      return "réussi";
    } catch (android.system.ErrnoException e) {
      return e.getMessage();
    } catch (Throwable t) {
      return t.getClass().getSimpleName();
    }
  }

  static void unixSockets() {
    check("AF_UNIX abstrait, SOCK_STREAM", () -> {
      FileDescriptor server = Os.socket(OsConstants.AF_UNIX, OsConstants.SOCK_STREAM, 0);
      Os.bind(server, android.system.UnixSocketAddress.createAbstract("aa-sonde"));
      Os.listen(server, 4);
      FileDescriptor client = Os.socket(OsConstants.AF_UNIX, OsConstants.SOCK_STREAM, 0);
      Os.connect(client, android.system.UnixSocketAddress.createAbstract("aa-sonde"));
      android.system.UnixSocketAddress peer = android.system.UnixSocketAddress.createAbstract("x");
      FileDescriptor accepted = Os.accept(server, peer);
      send(client, "bonjour");
      String got = receive(accepted, 64);
      String names = sunPath(Os.getsockname(accepted)) + " / pair " + sunPath(Os.getpeername(client)) + " / client "
          + sunPath(peer);
      String again = errno(() -> {
        FileDescriptor other = Os.socket(OsConstants.AF_UNIX, OsConstants.SOCK_STREAM, 0);
        Os.bind(other, android.system.UnixSocketAddress.createAbstract("aa-sonde"));
        return null;
      });
      String unknown = errno(() -> {
        Os.connect(Os.socket(OsConstants.AF_UNIX, OsConstants.SOCK_STREAM, 0),
            android.system.UnixSocketAddress.createAbstract("aa-absent"));
        return null;
      });
      Os.close(accepted);
      Os.close(client);
      Os.close(server);
      return got + ", " + names + ", rebind : " + again + ", inconnu : " + unknown;
    });
    check("AF_UNIX chemin, SOCK_SEQPACKET", () -> {
      File node = scratch("sonde.sock");
      node.delete();
      FileDescriptor server = Os.socket(OsConstants.AF_UNIX, OsConstants.SOCK_SEQPACKET, 0);
      Os.bind(server, android.system.UnixSocketAddress.createFileSystem(node.getPath()));
      int mode = (Integer) java.nio.file.Files.getAttribute(node.toPath(), "unix:mode");
      Os.listen(server, 4);
      FileDescriptor client = Os.socket(OsConstants.AF_UNIX, OsConstants.SOCK_SEQPACKET, 0);
      Os.connect(client, android.system.UnixSocketAddress.createFileSystem(node.getPath()));
      FileDescriptor accepted = Os.accept(server, null);
      send(client, "un");
      send(client, "deux");
      send(client, "abcdef");
      String records = receive(accepted, 64) + "|" + receive(accepted, 64) + "|" + receive(accepted, 3);
      send(client, "fin");
      records += "|" + receive(accepted, 64);
      String again = errno(() -> {
        Os.bind(Os.socket(OsConstants.AF_UNIX, OsConstants.SOCK_SEQPACKET, 0),
            android.system.UnixSocketAddress.createFileSystem(node.getPath()));
        return null;
      });
      String wrongType = errno(() -> {
        Os.connect(Os.socket(OsConstants.AF_UNIX, OsConstants.SOCK_STREAM, 0),
            android.system.UnixSocketAddress.createFileSystem(node.getPath()));
        return null;
      });
      Os.close(accepted);
      Os.close(client);
      Os.close(server);
      String closed = errno(() -> {
        Os.connect(Os.socket(OsConstants.AF_UNIX, OsConstants.SOCK_SEQPACKET, 0),
            android.system.UnixSocketAddress.createFileSystem(node.getPath()));
        return null;
      });
      boolean removed = node.delete();
      return "nœud 0" + Integer.toOctalString(mode >> 12) + ", enregistrements " + records + ", rebind : " + again
          + ", type : " + wrongType + ", après fermeture : " + closed + ", nœud supprimé " + removed;
    });
    check("AF_UNIX SOCK_DGRAM", () -> {
      FileDescriptor a = Os.socket(OsConstants.AF_UNIX, OsConstants.SOCK_DGRAM, 0);
      FileDescriptor b = Os.socket(OsConstants.AF_UNIX, OsConstants.SOCK_DGRAM, 0);
      Os.bind(b, android.system.UnixSocketAddress.createAbstract("aa-dgram"));
      byte[] ping = "ping".getBytes(StandardCharsets.US_ASCII);
      Os.sendto(a, ping, 0, ping.length, 0, android.system.UnixSocketAddress.createAbstract("aa-dgram"));
      Os.sendto(a, ping, 0, 2, 0, android.system.UnixSocketAddress.createAbstract("aa-dgram"));
      byte[] buf = new byte[16];
      int first = Os.recvfrom(b, buf, 0, buf.length, 0, null);
      int second = Os.recvfrom(b, buf, 0, buf.length, 0, null);
      String autobound = sunPath(Os.getsockname(a));
      String noPeer = errno(() -> {
        Os.write(Os.socket(OsConstants.AF_UNIX, OsConstants.SOCK_DGRAM, 0), ping, 0, 1);
        return null;
      });
      Os.close(a);
      Os.close(b);
      return "datagrammes de " + first + " et " + second + " octets, émetteur " + autobound + ", sans pair : " + noPeer;
    });
    check("socketpair SOCK_SEQPACKET et SOCK_DGRAM", () -> {
      FileDescriptor one = new FileDescriptor();
      FileDescriptor two = new FileDescriptor();
      Os.socketpair(OsConstants.AF_UNIX, OsConstants.SOCK_SEQPACKET, 0, one, two);
      send(one, "alpha");
      send(one, "beta");
      String got = receive(two, 64) + "|" + receive(two, 64);
      String peer = sunPath(Os.getpeername(two));
      Os.close(one);
      int end = Os.read(two, new byte[8], 0, 8);
      Os.close(two);
      FileDescriptor three = new FileDescriptor();
      FileDescriptor four = new FileDescriptor();
      Os.socketpair(OsConstants.AF_UNIX, OsConstants.SOCK_DGRAM, 0, three, four);
      send(four, "gamma");
      send(three, "delta");
      String datagrams = receive(three, 64) + "|" + receive(four, 64);
      Os.close(three);
      Os.close(four);
      return got + ", pair " + peer + ", lecture après fermeture " + end + ", datagrammes " + datagrams;
    });
    // SCM_RIGHTS (1, not in OsConstants): the receiver's descriptor shares the
    // sender's open file description, offset included.
    check("SCM_RIGHTS", () -> {
      File file = scratch("passe.txt");
      java.nio.file.Files.write(file.toPath(), "0123456789".getBytes(StandardCharsets.US_ASCII));
      Field descriptor = FileDescriptor.class.getDeclaredField("descriptor");
      descriptor.setAccessible(true);
      StringBuilder out = new StringBuilder();
      for (int type : new int[] {OsConstants.SOCK_SEQPACKET, OsConstants.SOCK_STREAM, OsConstants.SOCK_DGRAM}) {
        FileDescriptor opened = Os.open(file.getPath(), OsConstants.O_RDONLY, 0);
        Os.lseek(opened, 2, OsConstants.SEEK_SET);
        FileDescriptor one = new FileDescriptor();
        FileDescriptor two = new FileDescriptor();
        Os.socketpair(OsConstants.AF_UNIX, type, 0, one, two);
        byte[] fd = ByteBuffer.allocate(4).order(java.nio.ByteOrder.LITTLE_ENDIAN).putInt(descriptor.getInt(opened)).array();
        android.system.StructCmsghdr rights = new android.system.StructCmsghdr(OsConstants.SOL_SOCKET, 1, fd);
        Os.sendmsg(one, new android.system.StructMsghdr(null,
            new ByteBuffer[] {ByteBuffer.wrap("fd".getBytes(StandardCharsets.US_ASCII))},
            new android.system.StructCmsghdr[] {rights}, 0), 0);
        send(one, "suite");
        ByteBuffer in = ByteBuffer.allocate(16);
        android.system.StructMsghdr msg = new android.system.StructMsghdr(null, new ByteBuffer[] {in}, null, 0);
        int n = Os.recvmsg(two, msg, 0);
        android.system.StructCmsghdr got = msg.msg_control[0];
        FileDescriptor received = new FileDescriptor();
        descriptor.setInt(received, ByteBuffer.wrap(got.cmsg_data).order(java.nio.ByteOrder.LITTLE_ENDIAN).getInt());
        String viaReceived = receive(received, 3);
        String viaOriginal = receive(opened, 3);
        String next = receive(two, 16);
        out.append(type == OsConstants.SOCK_SEQPACKET ? "seqpacket" : type == OsConstants.SOCK_STREAM ? "flux" : "datagramme")
            .append(" ").append(n).append(" octets, niveau ").append(got.cmsg_level).append(" type ").append(got.cmsg_type)
            .append(", lu ").append(viaReceived).append(" puis ").append(viaOriginal).append(", suivi de ").append(next)
            .append(" ; ");
        Os.close(received);
        Os.close(opened);
        Os.close(one);
        Os.close(two);
      }
      FileDescriptor a = new FileDescriptor();
      FileDescriptor b = new FileDescriptor();
      Os.socketpair(OsConstants.AF_UNIX, OsConstants.SOCK_STREAM, 0, a, b);
      String bad = errno(() -> String.valueOf(Os.sendmsg(a, new android.system.StructMsghdr(null,
          new ByteBuffer[] {ByteBuffer.wrap(new byte[] {1})}, new android.system.StructCmsghdr[] {
              new android.system.StructCmsghdr(OsConstants.SOL_SOCKET, 1, new byte[] {(byte) 0x0f, 0x27, 0, 0})}, 0), 0)));
      Os.close(a);
      Os.close(b);
      file.delete();
      return out + "descripteur fermé : " + bad;
    });
    // sun.nio.ch.UnixDomainSockets: no public API of Android 17 reaches it
    // (no SocketChannel.open(UNIX)); its natives are checked by reflection.
    check("UnixDomainSockets par réflexion", () -> {
      Class<?> uds = Class.forName("sun.nio.ch.UnixDomainSockets");
      Method socket = uds.getDeclaredMethod("socket");
      Method bind = uds.getDeclaredMethod("bind", FileDescriptor.class, java.nio.file.Path.class);
      Method connect = uds.getDeclaredMethod("connect", FileDescriptor.class, java.nio.file.Path.class);
      Method accept = uds.getDeclaredMethod("accept", FileDescriptor.class, FileDescriptor.class, String[].class);
      Method local = uds.getDeclaredMethod("localAddress", FileDescriptor.class);
      for (Method m : new Method[] {socket, bind, connect, accept, local}) m.setAccessible(true);
      File node = scratch("sonde-nio.sock");
      node.delete();
      FileDescriptor server = (FileDescriptor) socket.invoke(null);
      bind.invoke(null, server, node.toPath());
      Os.listen(server, 2);
      FileDescriptor client = (FileDescriptor) socket.invoke(null);
      int connected = (Integer) connect.invoke(null, client, node.toPath());
      FileDescriptor accepted = new FileDescriptor();
      String[] peer = new String[1];
      int took = (Integer) accept.invoke(null, server, accepted, peer);
      send(client, "nio");
      String got = receive(accepted, 16);
      String name = local.invoke(null, server).toString();
      Os.close(accepted);
      Os.close(client);
      Os.close(server);
      node.delete();
      return got + ", connect " + connected + ", accept " + took + " de « " + peer[0] + " », adresse locale "
          + name.substring(name.lastIndexOf('/') + 1);
    });
  }

  static final class CountedMarker {}
}
