# The activity ShareProbe shares from: each time it is in front again, the probe goes on.
.class public Lcom/anyandroid/samples/share/MainActivity;
.super Landroid/app/Activity;

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method protected onResume()V
    .registers 1
    invoke-super {p0}, Landroid/app/Activity;->onResume()V
    invoke-static {p0}, Laa/host/ShareProbe;->resumed(Landroid/app/Activity;)V
    return-void
.end method
