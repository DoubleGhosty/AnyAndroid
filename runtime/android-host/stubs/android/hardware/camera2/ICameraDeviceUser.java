package android.hardware.camera2;

import android.hardware.camera2.impl.CameraMetadataNative;
import android.hardware.camera2.params.OutputConfiguration;
import android.hardware.camera2.params.SessionConfiguration;
import android.hardware.camera2.utils.OutputAndInputStreamIds;
import android.hardware.camera2.utils.SessionConfigurationAndStreamIds;
import android.hardware.camera2.utils.SubmitInfo;
import android.hardware.common.fmq.MQDescriptor;
import android.os.RemoteException;
import android.view.Surface;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface ICameraDeviceUser extends android.os.IInterface {
  abstract class Stub extends android.os.Binder implements ICameraDeviceUser {
    public Stub() {}

    public static ICameraDeviceUser asInterface(android.os.IBinder obj) {
      throw new RuntimeException("stub");
    }

    public android.os.IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }

  void disconnect() throws RemoteException;

  SubmitInfo submitRequest(CaptureRequest request, boolean streaming) throws RemoteException;

  SubmitInfo submitRequestList(CaptureRequest[] requestList, boolean streaming) throws RemoteException;

  long cancelRequest(int requestId) throws RemoteException;

  void beginConfigure() throws RemoteException;

  int[] endConfigure(int operatingMode, CameraMetadataNative sessionParams, long startTimeMs) throws RemoteException;

  boolean isSessionConfigurationSupported(SessionConfiguration sessionConfiguration) throws RemoteException;

  void deleteStream(int streamId) throws RemoteException;

  int createStream(OutputConfiguration outputConfiguration) throws RemoteException;

  int createInputStream(int width, int height, int format, boolean isMultiResolution) throws RemoteException;

  OutputAndInputStreamIds configureStreams(SessionConfigurationAndStreamIds configuration) throws RemoteException;

  Surface getInputSurface() throws RemoteException;

  CameraMetadataNative createDefaultRequest(int templateId) throws RemoteException;

  CameraMetadataNative getCameraInfo() throws RemoteException;

  void waitUntilIdle() throws RemoteException;

  long flush() throws RemoteException;

  void prepare(int streamId) throws RemoteException;

  void tearDown(int streamId) throws RemoteException;

  void prepare2(int maxCount, int streamId) throws RemoteException;

  void updateOutputConfiguration(int streamId, OutputConfiguration outputConfiguration) throws RemoteException;

  void updateOutputConfigurations(int[] streamIds, OutputConfiguration[] outputConfigurations) throws RemoteException;

  void finalizeOutputConfigurations(int streamId, OutputConfiguration outputConfiguration) throws RemoteException;

  MQDescriptor getCaptureResultMetadataQueue() throws RemoteException;

  void setCameraAudioRestriction(int mode) throws RemoteException;

  int getGlobalAudioRestriction() throws RemoteException;

  ICameraOfflineSession switchToOffline(ICameraDeviceCallbacks callbacks, int[] offlineOutputIds) throws RemoteException;

  boolean isPrimaryClient() throws RemoteException;

  SubmitInfo startStreaming(int[] streamIdxArray, int[] surfaceIdxArray) throws RemoteException;
}
