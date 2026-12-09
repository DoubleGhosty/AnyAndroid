# Équivalent Java :
#
#   public class EchoService extends Service {
#     @Override public void onCreate() { System.out.println("service : onCreate"); }
#     @Override public IBinder onBind(Intent intent) {
#       System.out.println("service : onBind " + intent.getAction());
#       return new Binder("echo");
#     }
#     @Override public boolean onUnbind(Intent intent) {
#       System.out.println("service : onUnbind");
#       return false;
#     }
#     @Override public void onDestroy() { System.out.println("service : onDestroy"); }
#   }

.class public Lcom/anyandroid/samples/bind/EchoService;
.super Landroid/app/Service;
.source "EchoService.java"

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Service;-><init>()V
    return-void
.end method

.method private static say(Ljava/lang/String;)V
    .registers 2
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v0, p0}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method

.method public onCreate()V
    .registers 2
    const-string v0, "service : onCreate"
    invoke-static {v0}, Lcom/anyandroid/samples/bind/EchoService;->say(Ljava/lang/String;)V
    return-void
.end method

.method public onBind(Landroid/content/Intent;)Landroid/os/IBinder;
    .registers 4
    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    const-string v1, "service : onBind "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {p1}, Landroid/content/Intent;->getAction()Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-static {v0}, Lcom/anyandroid/samples/bind/EchoService;->say(Ljava/lang/String;)V
    new-instance v0, Landroid/os/Binder;
    const-string v1, "echo"
    invoke-direct {v0, v1}, Landroid/os/Binder;-><init>(Ljava/lang/String;)V
    return-object v0
.end method

.method public onUnbind(Landroid/content/Intent;)Z
    .registers 3
    const-string v0, "service : onUnbind"
    invoke-static {v0}, Lcom/anyandroid/samples/bind/EchoService;->say(Ljava/lang/String;)V
    const/4 v0, 0x0
    return v0
.end method

.method public onDestroy()V
    .registers 2
    const-string v0, "service : onDestroy"
    invoke-static {v0}, Lcom/anyandroid/samples/bind/EchoService;->say(Ljava/lang/String;)V
    return-void
.end method
