package android.hardware.camera2.impl;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public class CaptureResultExtras {
  public CaptureResultExtras(int requestId, int subsequenceId, int afTriggerId, int precaptureTriggerId, long frameNumber,
      int partialResultCount, int errorStreamId, String errorPhysicalCameraId, long lastCompletedRegularFrameNumber,
      long lastCompletedReprocessFrameNumber, long lastCompletedZslFrameNumber, boolean hasReadoutTimestamp, long readoutTimestamp) {
    throw new RuntimeException("stub");
  }

  public int getRequestId() {
    throw new RuntimeException("stub");
  }

  public int getSubsequenceId() {
    throw new RuntimeException("stub");
  }

  public long getFrameNumber() {
    throw new RuntimeException("stub");
  }

  public int getErrorStreamId() {
    throw new RuntimeException("stub");
  }

  public long getLastCompletedRegularFrameNumber() {
    throw new RuntimeException("stub");
  }
}
