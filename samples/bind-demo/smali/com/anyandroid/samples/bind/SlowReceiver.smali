# Équivalent Java :
#
#   // Plus lent que BROADCAST_FG_TIMEOUT (10 s) : son résultat est abandonné.
#   public class SlowReceiver extends BroadcastReceiver {
#     @Override public void onReceive(Context context, Intent intent) {
#       setResultData("modifié trop tard");
#       SystemClock.sleep(13000);
#     }
#   }
.class public Lcom/anyandroid/samples/bind/SlowReceiver;
.super Landroid/content/BroadcastReceiver;
.source "SlowReceiver.java"

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/content/BroadcastReceiver;-><init>()V
    return-void
.end method

.method public onReceive(Landroid/content/Context;Landroid/content/Intent;)V
    .registers 5
    const-string v0, "modifié trop tard"
    invoke-virtual {p0, v0}, Landroid/content/BroadcastReceiver;->setResultData(Ljava/lang/String;)V
    const-wide/16 v0, 0x32c8
    invoke-static {v0, v1}, Landroid/os/SystemClock;->sleep(J)V
    return-void
.end method
