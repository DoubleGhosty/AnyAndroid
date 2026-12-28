package android.media;

import android.content.AttributionSourceState;
import android.media.audio.common.AudioAttributes;
import android.media.audio.common.AudioConfigBase;
import android.os.RemoteException;

public interface IAudioPolicyService extends android.os.IInterface {
  abstract class Stub extends android.os.Binder implements IAudioPolicyService {
    public Stub() {}

    public static IAudioPolicyService asInterface(android.os.IBinder obj) {
      throw new RuntimeException("stub");
    }

    public android.os.IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }

  GetInputForAttrResponse getInputForAttr(AudioAttributes attr, int input, int riid, int session,
      AttributionSourceState attributionSource, AudioConfigBase config, int flags, int selectedDeviceId) throws RemoteException;
  void startInput(int portId) throws RemoteException;
  void stopInput(int portId) throws RemoteException;
  void releaseInput(int portId) throws RemoteException;
  boolean isSourceActive(int source) throws RemoteException;
}
