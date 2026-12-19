# Équivalent Java :
#
#   // Récepteur du résultat de la diffusion ordonnée, dans le premier processus.
#   class OrderedResult extends BroadcastReceiver {
#     final MainActivity activity; final ServiceConnection conn;
#     @Override public void onReceive(Context context, Intent intent) {
#       System.out.println("diffusion ordonnée : " + getResultData());
#       activity.unbindService(conn);
#       System.out.println("unbindService distant");
#     }
#   }
.class public Lcom/anyandroid/samples/bind/OrderedResult;
.super Landroid/content/BroadcastReceiver;
.source "OrderedResult.java"

.field final activity:Lcom/anyandroid/samples/bind/MainActivity;
.field final conn:Landroid/content/ServiceConnection;

.method constructor <init>(Lcom/anyandroid/samples/bind/MainActivity;Landroid/content/ServiceConnection;)V
    .registers 3
    invoke-direct {p0}, Landroid/content/BroadcastReceiver;-><init>()V
    iput-object p1, p0, Lcom/anyandroid/samples/bind/OrderedResult;->activity:Lcom/anyandroid/samples/bind/MainActivity;
    iput-object p2, p0, Lcom/anyandroid/samples/bind/OrderedResult;->conn:Landroid/content/ServiceConnection;
    return-void
.end method

.method public onReceive(Landroid/content/Context;Landroid/content/Intent;)V
    .registers 6
    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    const-string v1, "diffusion ordonnée : "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {p0}, Landroid/content/BroadcastReceiver;->getResultData()Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    sget-object v2, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v2, v0}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    iget-object v0, p0, Lcom/anyandroid/samples/bind/OrderedResult;->activity:Lcom/anyandroid/samples/bind/MainActivity;
    iget-object v1, p0, Lcom/anyandroid/samples/bind/OrderedResult;->conn:Landroid/content/ServiceConnection;
    invoke-virtual {v0, v1}, Lcom/anyandroid/samples/bind/MainActivity;->unbindService(Landroid/content/ServiceConnection;)V
    const-string v0, "unbindService distant"
    invoke-virtual {v2, v0}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method
