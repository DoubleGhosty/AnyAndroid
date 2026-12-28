.class public Lcom/anyandroid/samples/platform/MicService;
.super Landroid/app/Service;

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Service;-><init>()V
    return-void
.end method

.method public onBind(Landroid/content/Intent;)Landroid/os/IBinder;
    .registers 3
    const/4 v0, 0x0
    return-object v0
.end method

# startForeground(1, intent.getParcelableExtra("notification")), START_NOT_STICKY.
.method public onStartCommand(Landroid/content/Intent;II)I
    .registers 7
    const-string v0, "notification"
    invoke-virtual {p1, v0}, Landroid/content/Intent;->getParcelableExtra(Ljava/lang/String;)Landroid/os/Parcelable;
    move-result-object v0
    check-cast v0, Landroid/app/Notification;
    const/4 v1, 0x1
    invoke-virtual {p0, v1, v0}, Lcom/anyandroid/samples/platform/MicService;->startForeground(ILandroid/app/Notification;)V
    const/4 v0, 0x2
    return v0
.end method
