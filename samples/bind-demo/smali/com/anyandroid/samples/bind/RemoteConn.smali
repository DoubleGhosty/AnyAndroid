# Équivalent Java :
#
#   public class RemoteConn implements ServiceConnection {
#     final MainActivity activity;
#     RemoteConn(MainActivity activity) { this.activity = activity; }
#     // Sur le fil principal : un appel synchrone au service distant (Binder.transact).
#     @Override public void onServiceConnected(ComponentName name, IBinder binder) {
#       Parcel data = Parcel.obtain();
#       Parcel reply = Parcel.obtain();
#       binder.transact(1, data, reply, 0);
#       System.out.println("distant : réponse " + reply.readInt());
#       data.recycle();
#       reply.recycle();
#       // Une diffusion ordonnée vers le processus « :remote » : son récepteur enregistré, puis
#       // son récepteur déclaré ; le résultat revient ici (OrderedResult délie le service).
#       Intent ping = new Intent("com.anyandroid.samples.bind.PING").setPackage(activity.getPackageName());
#       activity.sendOrderedBroadcast(ping, null, new OrderedResult(activity, this), null, 0, "départ", null);
#     }
#     @Override public void onServiceDisconnected(ComponentName name) {}
#   }
.class public Lcom/anyandroid/samples/bind/RemoteConn;
.super Ljava/lang/Object;
.implements Landroid/content/ServiceConnection;
.source "RemoteConn.java"

.field final activity:Lcom/anyandroid/samples/bind/MainActivity;

.method constructor <init>(Lcom/anyandroid/samples/bind/MainActivity;)V
    .registers 2
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    iput-object p1, p0, Lcom/anyandroid/samples/bind/RemoteConn;->activity:Lcom/anyandroid/samples/bind/MainActivity;
    return-void
.end method

.method public onServiceConnected(Landroid/content/ComponentName;Landroid/os/IBinder;)V
    .registers 12
    invoke-static {}, Landroid/os/Parcel;->obtain()Landroid/os/Parcel;
    move-result-object v0
    invoke-static {}, Landroid/os/Parcel;->obtain()Landroid/os/Parcel;
    move-result-object v1
    const/4 v2, 0x1
    const/4 v3, 0x0
    invoke-interface {p2, v2, v0, v1, v3}, Landroid/os/IBinder;->transact(ILandroid/os/Parcel;Landroid/os/Parcel;I)Z
    new-instance v2, Ljava/lang/StringBuilder;
    invoke-direct {v2}, Ljava/lang/StringBuilder;-><init>()V
    const-string v3, "distant : réponse "
    invoke-virtual {v2, v3}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v1}, Landroid/os/Parcel;->readInt()I
    move-result v3
    invoke-virtual {v2, v3}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    invoke-virtual {v2}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v2
    sget-object v3, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v3, v2}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    invoke-virtual {v0}, Landroid/os/Parcel;->recycle()V
    invoke-virtual {v1}, Landroid/os/Parcel;->recycle()V
    iget-object v0, p0, Lcom/anyandroid/samples/bind/RemoteConn;->activity:Lcom/anyandroid/samples/bind/MainActivity;
    new-instance v1, Landroid/content/Intent;
    const-string v2, "com.anyandroid.samples.bind.PING"
    invoke-direct {v1, v2}, Landroid/content/Intent;-><init>(Ljava/lang/String;)V
    invoke-virtual {v0}, Lcom/anyandroid/samples/bind/MainActivity;->getPackageName()Ljava/lang/String;
    move-result-object v2
    invoke-virtual {v1, v2}, Landroid/content/Intent;->setPackage(Ljava/lang/String;)Landroid/content/Intent;
    new-instance v3, Lcom/anyandroid/samples/bind/OrderedResult;
    invoke-direct {v3, v0, p0}, Lcom/anyandroid/samples/bind/OrderedResult;-><init>(Lcom/anyandroid/samples/bind/MainActivity;Landroid/content/ServiceConnection;)V
    const/4 v2, 0x0
    const/4 v4, 0x0
    const/4 v5, 0x0
    const-string v6, "départ"
    const/4 v7, 0x0
    invoke-virtual/range {v0 .. v7}, Lcom/anyandroid/samples/bind/MainActivity;->sendOrderedBroadcast(Landroid/content/Intent;Ljava/lang/String;Landroid/content/BroadcastReceiver;Landroid/os/Handler;ILjava/lang/String;Landroid/os/Bundle;)V
    return-void
.end method

.method public onServiceDisconnected(Landroid/content/ComponentName;)V
    .registers 2
    return-void
.end method
