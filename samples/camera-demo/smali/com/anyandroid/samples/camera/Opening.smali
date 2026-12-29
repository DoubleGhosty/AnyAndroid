#   final class Opening extends CameraDevice.StateCallback {
#     private final MainActivity activity;
#     Opening(MainActivity activity) { this.activity = activity; }
#     @Override public void onOpened(CameraDevice camera) { activity.opened(camera); }
#     @Override public void onDisconnected(CameraDevice camera) { activity.lost("caméra perdue"); }
#     @Override public void onError(CameraDevice camera, int error) { activity.lost("erreur " + error); }
#   }
.class final Lcom/anyandroid/samples/camera/Opening;
.super Landroid/hardware/camera2/CameraDevice$StateCallback;

.field private final activity:Lcom/anyandroid/samples/camera/MainActivity;

.method constructor <init>(Lcom/anyandroid/samples/camera/MainActivity;)V
    .registers 2
    invoke-direct {p0}, Landroid/hardware/camera2/CameraDevice$StateCallback;-><init>()V
    iput-object p1, p0, Lcom/anyandroid/samples/camera/Opening;->activity:Lcom/anyandroid/samples/camera/MainActivity;
    return-void
.end method

.method public onOpened(Landroid/hardware/camera2/CameraDevice;)V
    .registers 3
    iget-object v0, p0, Lcom/anyandroid/samples/camera/Opening;->activity:Lcom/anyandroid/samples/camera/MainActivity;
    invoke-virtual {v0, p1}, Lcom/anyandroid/samples/camera/MainActivity;->opened(Landroid/hardware/camera2/CameraDevice;)V
    return-void
.end method

.method public onDisconnected(Landroid/hardware/camera2/CameraDevice;)V
    .registers 4
    iget-object v0, p0, Lcom/anyandroid/samples/camera/Opening;->activity:Lcom/anyandroid/samples/camera/MainActivity;
    const-string v1, "caméra perdue"
    invoke-virtual {v0, v1}, Lcom/anyandroid/samples/camera/MainActivity;->lost(Ljava/lang/String;)V
    return-void
.end method

.method public onError(Landroid/hardware/camera2/CameraDevice;I)V
    .registers 6
    new-instance v1, Ljava/lang/StringBuilder;
    const-string v0, "erreur "
    invoke-direct {v1, v0}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-virtual {v1, p2}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v1
    iget-object v0, p0, Lcom/anyandroid/samples/camera/Opening;->activity:Lcom/anyandroid/samples/camera/MainActivity;
    invoke-virtual {v0, v1}, Lcom/anyandroid/samples/camera/MainActivity;->lost(Ljava/lang/String;)V
    return-void
.end method
