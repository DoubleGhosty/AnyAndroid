package aa.host;

import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.ICameraDeviceCallbacks;
import android.hardware.camera2.ICameraDeviceUser;
import android.hardware.camera2.ICameraOfflineSession;
import android.hardware.camera2.impl.CameraMetadataNative;
import android.hardware.camera2.params.OutputConfiguration;
import android.hardware.camera2.params.SessionConfiguration;
import android.hardware.camera2.utils.OutputAndInputStreamIds;
import android.hardware.camera2.utils.SessionConfigurationAndStreamIds;
import android.hardware.camera2.utils.SubmitInfo;
import android.hardware.common.fmq.MQDescriptor;
import android.os.ServiceSpecificException;
import android.view.Surface;

/**
 * An ICameraDeviceUser that refuses all: what the two that are one, the lease of CameraService and the {@link CameraDevice}
 * of the application, do not have to say.
 */
public abstract class CameraUser extends ICameraDeviceUser.Stub {
  private static ServiceSpecificException refused(String what) {
    return new ServiceSpecificException(10 /* ICameraService.ERROR_INVALID_OPERATION */, what + ": not supported");
  }

  @Override
  public void disconnect() {
    throw refused("disconnect");
  }

  @Override
  public SubmitInfo submitRequest(CaptureRequest request, boolean streaming) {
    throw refused("submitRequest");
  }

  @Override
  public SubmitInfo submitRequestList(CaptureRequest[] requestList, boolean streaming) {
    throw refused("submitRequestList");
  }

  @Override
  public long cancelRequest(int requestId) {
    throw refused("cancelRequest");
  }

  @Override
  public void beginConfigure() {
    throw refused("beginConfigure");
  }

  @Override
  public int[] endConfigure(int operatingMode, CameraMetadataNative sessionParams, long startTimeMs) {
    throw refused("endConfigure");
  }

  @Override
  public boolean isSessionConfigurationSupported(SessionConfiguration sessionConfiguration) {
    throw refused("isSessionConfigurationSupported");
  }

  @Override
  public void deleteStream(int streamId) {
    throw refused("deleteStream");
  }

  @Override
  public int createStream(OutputConfiguration outputConfiguration) {
    throw refused("createStream");
  }

  @Override
  public int createInputStream(int width, int height, int format, boolean isMultiResolution) {
    throw refused("createInputStream");
  }

  @Override
  public OutputAndInputStreamIds configureStreams(SessionConfigurationAndStreamIds configuration) {
    throw refused("configureStreams");
  }

  @Override
  public Surface getInputSurface() {
    throw refused("getInputSurface");
  }

  @Override
  public CameraMetadataNative createDefaultRequest(int templateId) {
    throw refused("createDefaultRequest");
  }

  @Override
  public CameraMetadataNative getCameraInfo() {
    throw refused("getCameraInfo");
  }

  @Override
  public void waitUntilIdle() {
    throw refused("waitUntilIdle");
  }

  @Override
  public long flush() {
    throw refused("flush");
  }

  @Override
  public void prepare(int streamId) {
    throw refused("prepare");
  }

  @Override
  public void tearDown(int streamId) {
    throw refused("tearDown");
  }

  @Override
  public void prepare2(int maxCount, int streamId) {
    throw refused("prepare2");
  }

  @Override
  public void updateOutputConfiguration(int streamId, OutputConfiguration outputConfiguration) {
    throw refused("updateOutputConfiguration");
  }

  @Override
  public void updateOutputConfigurations(int[] streamIds, OutputConfiguration[] outputConfigurations) {
    throw refused("updateOutputConfigurations");
  }

  @Override
  public void finalizeOutputConfigurations(int streamId, OutputConfiguration outputConfiguration) {
    throw refused("finalizeOutputConfigurations");
  }

  @Override
  public MQDescriptor getCaptureResultMetadataQueue() {
    throw refused("getCaptureResultMetadataQueue");
  }

  @Override
  public void setCameraAudioRestriction(int mode) {
    throw refused("setCameraAudioRestriction");
  }

  @Override
  public int getGlobalAudioRestriction() {
    throw refused("getGlobalAudioRestriction");
  }

  @Override
  public ICameraOfflineSession switchToOffline(ICameraDeviceCallbacks callbacks, int[] offlineOutputIds) {
    throw refused("switchToOffline");
  }

  @Override
  public boolean isPrimaryClient() {
    throw refused("isPrimaryClient");
  }

  @Override
  public SubmitInfo startStreaming(int[] streamIdxArray, int[] surfaceIdxArray) {
    throw refused("startStreaming");
  }
}
