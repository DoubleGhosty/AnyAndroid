package android.app.job;

public interface IJobCallback {
  abstract class Stub extends android.os.Binder implements IJobCallback {
    public Stub() {}
  }

  void acknowledgeStartMessage(int jobId, boolean ongoing);

  void acknowledgeStopMessage(int jobId, boolean reschedule);

  JobWorkItem dequeueWork(int jobId);

  boolean completeWork(int jobId, int workId);

  void jobFinished(int jobId, boolean reschedule);

  void acknowledgeGetTransferredDownloadBytesMessage(int jobId, int workId, long transferredBytes);

  void acknowledgeGetTransferredUploadBytesMessage(int jobId, int workId, long transferredBytes);

  void handleAbandonedJob(int jobId);

  void handleAbandonedJobAsync(int jobId);

  void setNotification(int jobId, int notificationId, android.app.Notification notification, int jobEndNotificationPolicy);

  void updateEstimatedNetworkBytes(int jobId, JobWorkItem item, long downloadBytes, long uploadBytes);

  void updateTransferredNetworkBytes(int jobId, JobWorkItem item, long transferredDownloadBytes, long transferredUploadBytes);
}
