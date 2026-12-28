# Équivalent Java :
#
#   public class Receiver extends BroadcastReceiver {
#     // Un message de la console Firebase : ses titre et texte, comme FirebaseMessagingService les lit.
#     @Override public void onReceive(Context context, Intent intent) {
#       String line = intent.getStringExtra("gcm.notification.title") + " : "
#           + intent.getStringExtra("gcm.notification.body");
#       System.out.println("message reçu : " + line);
#       MainActivity.show(line);
#     }
#   }

.class public Ldev/anyandroid/fcm/Receiver;
.super Landroid/content/BroadcastReceiver;
.source "Receiver.java"

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/content/BroadcastReceiver;-><init>()V
    return-void
.end method

.method public onReceive(Landroid/content/Context;Landroid/content/Intent;)V
    .registers 6
    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    const-string v1, "gcm.notification.title"
    invoke-virtual {p2, v1}, Landroid/content/Intent;->getStringExtra(Ljava/lang/String;)Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const-string v1, " : "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const-string v1, "gcm.notification.body"
    invoke-virtual {p2, v1}, Landroid/content/Intent;->getStringExtra(Ljava/lang/String;)Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    const-string v1, "message reçu : "
    invoke-virtual {v1, v0}, Ljava/lang/String;->concat(Ljava/lang/String;)Ljava/lang/String;
    move-result-object v1
    sget-object v2, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v2, v1}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    invoke-static {v0}, Ldev/anyandroid/fcm/MainActivity;->show(Ljava/lang/String;)V
    return-void
.end method
