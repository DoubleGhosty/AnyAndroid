# UpdatingApp leaves something, then says what it finds.
.class public Lcom/anyandroid/samples/updating/MainActivity;
.super Landroid/app/Activity;

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 2
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    invoke-static {p0}, Laa/host/UpdatingApp;->shown(Landroid/app/Activity;)V
    return-void
.end method
