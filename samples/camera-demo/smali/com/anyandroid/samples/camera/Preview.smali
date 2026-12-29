#   final class Preview extends CameraCaptureSession.StateCallback {
#     private final MainActivity activity;
#     Preview(MainActivity activity) { this.activity = activity; }
#     @Override public void onConfigured(CameraCaptureSession session) { activity.preview(session); }
#     @Override public void onConfigureFailed(CameraCaptureSession session) { activity.lost("session refusée"); }
#   }
.class final Lcom/anyandroid/samples/camera/Preview;
.super Landroid/hardware/camera2/CameraCaptureSession$StateCallback;

.field private final activity:Lcom/anyandroid/samples/camera/MainActivity;

.method constructor <init>(Lcom/anyandroid/samples/camera/MainActivity;)V
    .registers 2
    invoke-direct {p0}, Landroid/hardware/camera2/CameraCaptureSession$StateCallback;-><init>()V
    iput-object p1, p0, Lcom/anyandroid/samples/camera/Preview;->activity:Lcom/anyandroid/samples/camera/MainActivity;
    return-void
.end method

.method public onConfigured(Landroid/hardware/camera2/CameraCaptureSession;)V
    .registers 3
    iget-object v0, p0, Lcom/anyandroid/samples/camera/Preview;->activity:Lcom/anyandroid/samples/camera/MainActivity;
    invoke-virtual {v0, p1}, Lcom/anyandroid/samples/camera/MainActivity;->preview(Landroid/hardware/camera2/CameraCaptureSession;)V
    return-void
.end method

.method public onConfigureFailed(Landroid/hardware/camera2/CameraCaptureSession;)V
    .registers 4
    iget-object v0, p0, Lcom/anyandroid/samples/camera/Preview;->activity:Lcom/anyandroid/samples/camera/MainActivity;
    const-string v1, "session refusée"
    invoke-virtual {v0, v1}, Lcom/anyandroid/samples/camera/MainActivity;->lost(Ljava/lang/String;)V
    return-void
.end method
