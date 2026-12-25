package aa.host.services;

import aa.host.Reflect;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ProviderInfo;
import android.content.pm.ServiceInfo;
import android.os.IBinder;
import android.os.ParcelFileDescriptor;
import android.os.RemoteCallback;
import android.os.storage.StorageVolume;

/**
 * StorageSessionController and StorageUserConnection (system_server), reduced to the user's
 * emulated volume: the ExternalStorageService of the package of MediaStore's provider
 * (MediaProvider) is bound, given its FUSE session, then told that the volume is mounted, so that
 * it attaches it and scans it (ExternalStorageServiceImpl.onVolumeStateChanged): the files already
 * in /sdcard, as those that `exec --push` puts there, are then in MediaStore.
 *
 * <p>A phone does this at boot, which starts MediaProvider. Here it is done once something else
 * has started MediaProvider's process: a start costs several seconds and most applications never
 * ask for it.
 *
 * <p>The session runs MediaProvider's own FUSE daemon (libfuse_jni), without which it waits 20
 * seconds at every backup of its database (kept by the daemon) and refuses to open files. Its
 * device is a socket whose other end, here, is all there is of the kernel's side: FUSE_INIT, then
 * nothing more. /sdcard stays a folder of the host that the processes reach directly, so a file
 * written there without MediaStore after the scan stays unknown to it until the next one, and the
 * daemon hides or redacts nothing (vfs.cpp hides the other applications' own directories).
 */
final class StorageSessions extends android.app.IServiceConnection.Stub {
  private static final String SERVICE_INTERFACE = "android.service.storage.ExternalStorageService";
  private static final String BIND_PERMISSION = "android.permission.BIND_EXTERNAL_STORAGE_SERVICE";
  private static final String EXTRA_ERROR = "android.service.storage.extra.error";
  private static final long BIND_AUTO_CREATE = 1, BIND_IMPORTANT = 64;
  private static final String SESSION = "emulated;0";
  private static final int FLAG_SESSION_TYPE_FUSE = 1, FLAG_SESSION_ATTRIBUTE_INDEXABLE = 2;
  private static final int SOCK_SEQPACKET = 5;  // whole messages, as /dev/fuse

  private final PackageService packages;
  private final ActiveServices services;
  private boolean bound;

  StorageSessions(PackageService packages, ActiveServices services) {
    this.packages = packages;
    this.services = services;
  }

  /**
   * A process of `packageName` has attached. Another package's only (it comes from the image,
   * whose packages are known by then): looking for MediaStore's provider otherwise would read them.
   */
  void processAttached(String packageName) {
    synchronized (this) {
      if (bound || packages.ours(packageName)) return;
    }
    Thread t = new Thread(() -> bind(packageName), "StorageUserConnection");
    t.setDaemon(true);
    t.start();
  }

  /** StorageSessionController.initExternalStorageServiceComponent, then connectIfNeeded. */
  private void bind(String packageName) {
    try {
      ProviderInfo provider = packages.resolveContentProvider("media", 0, 0);
      if (provider == null || !packageName.equals(provider.packageName)) return;
      ServiceInfo info = packages.resolveService(new Intent(SERVICE_INTERFACE).setPackage(packageName), null, 0);
      if (info == null || !BIND_PERMISSION.equals(info.permission)) {
        System.err.println("W/StorageSessionController: no ExternalStorageService in " + packageName);
        return;
      }
      synchronized (this) {
        if (bound) return;
        bound = true;
      }
      services.bindService(new Intent().setComponent(new ComponentName(info.packageName, info.name)), null, this,
          BIND_AUTO_CREATE | BIND_IMPORTANT);
    } catch (RuntimeException e) {
      System.err.println("W/StorageSessionController: Failed to bind to the ExternalStorageService: " + e);
    }
  }

  /**
   * onServiceConnected: the session, then the volume's state. Also after a death of MediaProvider:
   * the binding starts it again, and StorageManagerService mounts the volumes anew
   * (resetUserSessions).
   */
  @Override
  public void connected(ComponentName name, IBinder service, android.app.IBinderSession session, boolean dead) {
    if (service == null || dead) return;
    Object target = Reflect.callStatic(Reflect.type("android.service.storage.IExternalStorageService$Stub"),
        "asInterface", service);
    Object[] ends = (Object[]) Reflect.callStatic(Reflect.type("android.os.ParcelFileDescriptor"), "createSocketPair",
        SOCK_SEQPACKET);
    Thread kernel = new Thread(() -> serveDevice((ParcelFileDescriptor) ends[0]), "fuse");
    kernel.setDaemon(true);
    kernel.start();
    try {
      Reflect.call(target, "startSession", SESSION, FLAG_SESSION_TYPE_FUSE | FLAG_SESSION_ATTRIBUTE_INDEXABLE, ends[1],
          "/storage/emulated", "/data/media", new RemoteCallback(result -> {
            report("Failed to start session: " + SESSION, result);
            StorageVolume volume = StorageService.primaryVolume(0);
            Reflect.call(target, "notifyVolumeStateChanged", SESSION, volume, new RemoteCallback(
                state -> report("Failed to notify volume state changed for vol : " + volume, state)));
          }));
    } finally {
      Reflect.call(ends[1], "close");
    }
  }

  private static void report(String what, android.os.Bundle result) {
    Object error = result.get(EXTRA_ERROR);
    if (error != null) System.err.println("W/StorageSessionController: " + what + ": " + error);
  }

  /**
   * The kernel's side of /dev/fuse: FUSE_INIT of protocol 7.13 (before splice, which the bionic
   * shims do not have), whose answer starts the daemon, then the daemon's notifications
   * (FUSE_NOTIFY_INVAL_ENTRY…) read and dropped, there being no cache to invalidate, until the
   * daemon's process ends.
   */
  private static void serveDevice(ParcelFileDescriptor device) {
    java.io.FileDescriptor fd = (java.io.FileDescriptor) Reflect.call(device, "getFileDescriptor");
    try {
      // struct fuse_in_header, then struct fuse_init_in (linux/fuse.h).
      int length = 40 + 64;
      java.nio.ByteBuffer init = java.nio.ByteBuffer.allocate(length).order(java.nio.ByteOrder.LITTLE_ENDIAN);
      init.putInt(length).putInt(26 /* FUSE_INIT */).putLong(1 /* unique */);
      init.putInt(40, 7).putInt(44, 13).putInt(48, 128 * 1024 /* max_readahead */);
      android.system.Os.write(fd, init.array(), 0, length);
      byte[] answer = new byte[64 * 1024];
      int n = android.system.Os.read(fd, answer, 0, answer.length);
      int error = n < 16 ? 0 : java.nio.ByteBuffer.wrap(answer).order(java.nio.ByteOrder.LITTLE_ENDIAN).getInt(4);
      if (n < 16 || error != 0) System.err.println("W/StorageSessionController: FUSE_INIT: " + n + " bytes, error " + error);
      while (n > 0) n = android.system.Os.read(fd, answer, 0, answer.length);
    } catch (android.system.ErrnoException | java.io.IOException e) {
      // The daemon's process has died: the binding starts another one, with its own session.
    } finally {
      Reflect.call(device, "close");
    }
  }
}
