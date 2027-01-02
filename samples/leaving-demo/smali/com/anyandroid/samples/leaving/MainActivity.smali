# LeavingApp says what the application finds of itself, then leaves something everywhere.
.class public Lcom/anyandroid/samples/leaving/MainActivity;
.super Landroid/app/Activity;

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 2
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    invoke-static {p0}, Laa/host/LeavingApp;->shown(Landroid/app/Activity;)V
    return-void
.end method
