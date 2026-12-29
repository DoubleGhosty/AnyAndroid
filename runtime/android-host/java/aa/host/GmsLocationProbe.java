package aa.host;

import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.location.Location;
import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.Parcel;
import android.os.RemoteException;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * Self-test (--probe) of an application on a device with Google Play services: FusedLocationProviderClient, whose service
 * is Google's GmsCore (e2e process-gms-location). Without its library: the binder calls it makes, binding the service,
 * IGmsServiceBroker.getService, then getCurrentLocation of IGoogleLocationManagerService. GmsCore has its position from
 * LocationManager, hence from the simulated source.
 */
public final class GmsLocationProbe {
  private GmsLocationProbe() {}

  private static final String SERVICE = "com.google.android.gms.location.internal.IGoogleLocationManagerService";
  private static final LinkedBlockingQueue<Object> answers = new LinkedBlockingQueue<>();

  // SafeParcelable: a header (its size << 16 | identifier; 0xffff for a size in the next int), then fields alike.
  private static int begin(Parcel p, int id) {
    p.writeInt(0xffff0000 | id);
    p.writeInt(0);
    return p.dataPosition();
  }

  private static void end(Parcel p, int start) {
    int end = p.dataPosition();
    p.setDataPosition(start - 4);
    p.writeInt(end - start);
    p.setDataPosition(end);
  }

  private static void field(Parcel p, int id, int value) {
    p.writeInt(4 << 16 | id);
    p.writeInt(value);
  }

  private static void field(Parcel p, int id, long value) {
    p.writeInt(8 << 16 | id);
    p.writeLong(value);
  }

  /** The integer field `wanted` of a SafeParcelable, which is read whole. */
  private static int read(Parcel p, int wanted) {
    int header = p.readInt();
    int size = header >>> 16 == 0xffff ? p.readInt() : header >>> 16;
    int end = p.dataPosition() + size, value = -1;
    while (p.dataPosition() < end) {
      int field = p.readInt();
      int length = field >>> 16 == 0xffff ? p.readInt() : field >>> 16;
      int next = p.dataPosition() + length;
      if ((field & 0xffff) == wanted) value = p.readInt();
      p.setDataPosition(next);
    }
    p.setDataPosition(end);
    return value;
  }

  /** IGmsCallbacks: the service, or the status of a refusal. */
  private static final class Callbacks extends Binder {
    @Override
    protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
      if (code != 1 && code != 3) return super.onTransact(code, data, reply, flags);
      data.enforceInterface("com.google.android.gms.common.internal.IGmsCallbacks");
      int status = data.readInt();
      IBinder service = data.readStrongBinder();
      answers.add(status == 0 && service != null ? service : "refus " + status);
      if (reply != null) reply.writeNoException();
      return true;
    }
  }

  /** ILocationStatusCallback. */
  private static final class Result extends Binder {
    @Override
    protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
      if (code != 1) return super.onTransact(code, data, reply, flags);
      data.enforceInterface("com.google.android.gms.location.internal.ILocationStatusCallback");
      int status = data.readInt() == 0 ? -1 : read(data, 1);
      Object location = data.readInt() == 0 ? "rien" : Reflect.call(Reflect.getStatic(Location.class, "CREATOR"), "createFromParcel", data);
      answers.add("état " + status + ", " + LocationClient.describe(location));
      if (reply != null) reply.writeNoException();
      return true;
    }
  }

  private static IBinder connect(Context context, String pkg) throws Exception {
    Intent intent = new Intent("com.google.android.location.internal.GoogleLocationManagerService.START");
    intent.setPackage("com.google.android.gms");
    ServiceConnection connection = new ServiceConnection() {
      @Override
      public void onServiceConnected(ComponentName name, IBinder service) {
        answers.add(service);
      }

      @Override
      public void onServiceDisconnected(ComponentName name) {}
    };
    if (!(Boolean) Reflect.call(context, "bindService", intent, connection, 1)) throw new IllegalStateException("service absent");
    IBinder broker = (IBinder) answers.poll(40, TimeUnit.SECONDS);
    if (broker == null) throw new IllegalStateException("service non lié");
    Parcel data = Parcel.obtain(), reply = Parcel.obtain();
    data.writeInterfaceToken("com.google.android.gms.common.internal.IGmsServiceBroker");
    data.writeStrongBinder(new Callbacks());
    data.writeInt(1);
    int request = begin(data, 0x4f45);
    field(data, 1, 6);
    field(data, 2, 23);  // the location service
    field(data, 3, 12451000);
    int name = begin(data, 4);
    data.writeString(pkg);
    end(data, name);
    int extras = begin(data, 7);
    data.writeBundle(new Bundle());
    end(data, extras);
    end(data, request);
    broker.transact(46, data, reply, 0);
    reply.readException();
    Object service = answers.poll(40, TimeUnit.SECONDS);
    if (!(service instanceof IBinder)) throw new IllegalStateException("getService : " + service);
    return (IBinder) service;
  }

  private static Object current(IBinder service, long duration) throws Exception {
    Parcel data = Parcel.obtain(), reply = Parcel.obtain();
    data.writeInterfaceToken(SERVICE);
    data.writeInt(1);
    int request = begin(data, 0x4f45);  // CurrentLocationRequest
    field(data, 1, 0L);        // maxUpdateAgeMillis
    field(data, 2, 0);         // GRANULARITY_PERMISSION_LEVEL
    field(data, 3, 100);       // PRIORITY_HIGH_ACCURACY
    field(data, 4, duration);  // durationMillis
    end(data, request);
    data.writeStrongBinder(new Result());
    service.transact(87, data, reply, 0);
    reply.readException();
    Object answer = answers.poll(40, TimeUnit.SECONDS);
    return answer == null ? "pas de réponse ; " + ProcessLauncher.locationFromProbe() : answer;
  }

  public static Object run(Object app) {
    LocationClient.start(() -> {
      Context context = (Context) app;
      String pkg = (String) Reflect.call(context, "getPackageName");
      ProcessLauncher.permissionFromProbe(pkg, LocationClient.COARSE, true);
      try {
        IBinder service = connect(context, pkg);
        LocationClient.say("Google, service : " + Reflect.call(service, "getInterfaceDescriptor"));
        // GmsCore asks the GPS for no approximate client: it waits for its own position, by Wi-Fi, that nothing gives here.
        LocationClient.say("Google, approchée : " + current(service, 3000));
        ProcessLauncher.permissionFromProbe(pkg, LocationClient.FINE, true);
        LocationClient.say("Google, précise : " + current(service, 30000));
        LocationClient.say("Google, encore : " + current(service, 30000));
        ProcessLauncher.permissionFromProbe(pkg, LocationClient.FINE, false);
        LocationClient.say("Google, de nouveau approchée : " + current(service, 3000));
      } catch (Exception e) {
        throw new IllegalStateException(e);
      }
    });
    return Boolean.FALSE;
  }
}
