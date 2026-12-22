# Équivalent Java :
#
#   // Diffusion explicite vers le récepteur exporté d'une application de l'image (DeskClock) :
#   // le système la livre dans le processus de ce paquet, démarré pour elle (ADR-012 M1 bis).
#   public class PingOtherPackage extends Activity {
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       Intent i = new Intent("com.anyandroid.samples.bind.HELLO");
#       i.setComponent(new ComponentName("com.android.deskclock", "com.android.deskclock.AlarmInitReceiver"));
#       sendBroadcast(i);
#       System.out.println("principal : diffusion envoyée à DeskClock");
#     }
#   }
.class public Lcom/anyandroid/samples/bind/PingOtherPackage;
.super Landroid/app/Activity;
.source "PingOtherPackage.java"

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 6
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    new-instance v0, Landroid/content/Intent;
    const-string v1, "com.anyandroid.samples.bind.HELLO"
    invoke-direct {v0, v1}, Landroid/content/Intent;-><init>(Ljava/lang/String;)V
    new-instance v1, Landroid/content/ComponentName;
    const-string v2, "com.android.deskclock"
    const-string v3, "com.android.deskclock.AlarmInitReceiver"
    invoke-direct {v1, v2, v3}, Landroid/content/ComponentName;-><init>(Ljava/lang/String;Ljava/lang/String;)V
    invoke-virtual {v0, v1}, Landroid/content/Intent;->setComponent(Landroid/content/ComponentName;)Landroid/content/Intent;
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/bind/PingOtherPackage;->sendBroadcast(Landroid/content/Intent;)V
    const-string v1, "principal : diffusion envoyée à DeskClock"
    sget-object v2, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v2, v1}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method
