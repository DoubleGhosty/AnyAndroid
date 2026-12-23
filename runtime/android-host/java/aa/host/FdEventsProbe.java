package aa.host;

import android.os.Handler;
import android.os.Looper;
import java.io.FileDescriptor;
import java.lang.reflect.Proxy;

/**
 * MessageQueue.addOnFileDescriptorEventListener on the main Looper (NativeMessageQueue's
 * setFileDescriptorEvents and handleEvent): the read end of a pipe is watched; bytes written by
 * another thread arrive as EVENT_INPUT and are read on the looper thread; once the writer closes
 * its end, the end of the stream is read and the listener answers 0 (no longer watched). A
 * regular file is refused, as epoll refuses it.
 */
public final class FdEventsProbe {
  private FdEventsProbe() {}

  private static final int EVENT_INPUT = 1, EVENT_ERROR = 4;

  public static void main(String[] args) throws Exception {
    Reflect.callStatic(Looper.class, "prepare");  // the main thread's own Looper, which may quit (not the main Looper)
    Thread mainThread = Thread.currentThread();
    Object queue = Reflect.call(Looper.myLooper(), "getQueue");
    Class<?> os = Class.forName("android.system.Os");
    FileDescriptor[] pipe = (FileDescriptor[]) os.getMethod("pipe").invoke(null);
    StringBuilder got = new StringBuilder();
    int[] calls = {0};
    Class<?> listenerType = Class.forName("android.os.MessageQueue$OnFileDescriptorEventListener");
    Object listener = Proxy.newProxyInstance(FdEventsProbe.class.getClassLoader(), new Class<?>[] {listenerType},
        (proxy, method, a) -> {
          if (!method.getName().equals("onFileDescriptorEvents")) return null;
          calls[0]++;
          int events = (Integer) a[1];
          byte[] buf = new byte[64];
          int n = (Integer) os.getMethod("read", FileDescriptor.class, byte[].class, int.class, int.class)
              .invoke(null, a[0], buf, 0, buf.length);
          if (n > 0) {
            got.append(new String(buf, 0, n, java.nio.charset.StandardCharsets.UTF_8));
            System.out.println("descripteurs : événement " + ((events & EVENT_INPUT) != 0 ? "INPUT" : "")
                + ((events & EVENT_ERROR) != 0 ? " ERROR" : "") + ", lu « " + got + " » sur le fil "
                + (Thread.currentThread() == mainThread ? "principal" : "autre"));
            return EVENT_INPUT | EVENT_ERROR;
          }
          System.out.println("descripteurs : fin du flux après " + calls[0] + " événements, écouteur retiré");
          Reflect.call(Looper.myLooper(), "quitSafely");
          return 0;
        });
    Reflect.call(queue, "addOnFileDescriptorEventListener", pipe[0], EVENT_INPUT | EVENT_ERROR, listener);
    // A regular file cannot be watched (epoll_ctl: EPERM); the listener is never called.
    java.io.File file = java.io.File.createTempFile("aa-fd", ".txt");
    java.io.FileInputStream regular = new java.io.FileInputStream(file);
    Object never = Proxy.newProxyInstance(FdEventsProbe.class.getClassLoader(), new Class<?>[] {listenerType},
        (proxy, method, a) -> {
          System.out.println("descripteurs : un fichier ordinaire a été signalé (inattendu)");
          return 0;
        });
    Reflect.call(queue, "addOnFileDescriptorEventListener", regular.getFD(), EVENT_INPUT, never);
    Thread writer = new Thread(() -> {
      try {
        Thread.sleep(300);
        os.getMethod("write", FileDescriptor.class, byte[].class, int.class, int.class)
            .invoke(null, pipe[1], "bonjour".getBytes(java.nio.charset.StandardCharsets.UTF_8), 0, 7);
        Thread.sleep(300);
        os.getMethod("close", FileDescriptor.class).invoke(null, pipe[1]);
      } catch (ReflectiveOperationException | InterruptedException e) {
        throw new IllegalStateException(e);
      }
    }, "writer");
    writer.start();
    new Handler(Looper.myLooper()).postDelayed(() -> {
      System.out.println("descripteurs : délai dépassé");
      Reflect.call(Looper.myLooper(), "quitSafely");
    }, 10_000);
    Reflect.callStatic(Looper.class, "loop");
    regular.close();
    file.delete();
  }
}
