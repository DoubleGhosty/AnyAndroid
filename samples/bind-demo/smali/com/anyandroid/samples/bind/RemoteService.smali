# Équivalent Java :
#
#   // Déclaré dans un autre processus (android:process=":remote").
#   public class RemoteService extends Service {
#     @Override public IBinder onBind(Intent intent) { return new WaitBinder(); }
#   }
.class public Lcom/anyandroid/samples/bind/RemoteService;
.super Landroid/app/Service;
.source "RemoteService.java"

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Service;-><init>()V
    return-void
.end method

.method public onBind(Landroid/content/Intent;)Landroid/os/IBinder;
    .registers 3
    new-instance v0, Lcom/anyandroid/samples/bind/WaitBinder;
    invoke-direct {v0}, Lcom/anyandroid/samples/bind/WaitBinder;-><init>()V
    return-object v0
.end method
