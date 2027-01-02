# What is shared with this application: ShareProbe reads it, then the activity ends.
.class public Lcom/anyandroid/samples/share/target/ReceiveActivity;
.super Landroid/app/Activity;

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 2
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    invoke-static {p0}, Laa/host/ShareProbe;->received(Landroid/app/Activity;)V
    invoke-virtual {p0}, Lcom/anyandroid/samples/share/target/ReceiveActivity;->finish()V
    return-void
.end method
