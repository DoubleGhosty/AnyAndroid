# Équivalent Java :
#
#   // Le Binder du service distant : il attend que son fil principal serve un message, comme
#   // Volley livre ses réponses par Looper.getMainLooper(). Sur un téléphone, ce fil principal
#   // est celui du processus distant, libre pendant que l'appelant attend.
#   public class WaitBinder extends Binder {
#     @Override protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) {
#       System.out.println("distant : onTransact sur un fil de liaison " + Thread.currentThread().getName().startsWith("binder:"));
#       CountDownLatch latch = new CountDownLatch(1);
#       new Handler(Looper.getMainLooper()).post(new Release(latch));
#       latch.await();
#       reply.writeInt(42);
#       return true;
#     }
#   }
.class public Lcom/anyandroid/samples/bind/WaitBinder;
.super Landroid/os/Binder;
.source "WaitBinder.java"

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/os/Binder;-><init>()V
    return-void
.end method

.method protected onTransact(ILandroid/os/Parcel;Landroid/os/Parcel;I)Z
    .registers 10
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    new-instance v1, Ljava/lang/StringBuilder;
    invoke-direct {v1}, Ljava/lang/StringBuilder;-><init>()V
    const-string v2, "distant : onTransact sur un fil de liaison "
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-static {}, Ljava/lang/Thread;->currentThread()Ljava/lang/Thread;
    move-result-object v2
    invoke-virtual {v2}, Ljava/lang/Thread;->getName()Ljava/lang/String;
    move-result-object v2
    const-string v3, "binder:"
    invoke-virtual {v2, v3}, Ljava/lang/String;->startsWith(Ljava/lang/String;)Z
    move-result v2
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Z)Ljava/lang/StringBuilder;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    new-instance v1, Ljava/util/concurrent/CountDownLatch;
    const/4 v2, 0x1
    invoke-direct {v1, v2}, Ljava/util/concurrent/CountDownLatch;-><init>(I)V
    new-instance v2, Landroid/os/Handler;
    invoke-static {}, Landroid/os/Looper;->getMainLooper()Landroid/os/Looper;
    move-result-object v3
    invoke-direct {v2, v3}, Landroid/os/Handler;-><init>(Landroid/os/Looper;)V
    new-instance v3, Lcom/anyandroid/samples/bind/Release;
    invoke-direct {v3, v1}, Lcom/anyandroid/samples/bind/Release;-><init>(Ljava/util/concurrent/CountDownLatch;)V
    invoke-virtual {v2, v3}, Landroid/os/Handler;->post(Ljava/lang/Runnable;)Z
    invoke-virtual {v1}, Ljava/util/concurrent/CountDownLatch;->await()V
    const/16 v0, 0x2a
    invoke-virtual {p3, v0}, Landroid/os/Parcel;->writeInt(I)V
    const/4 v0, 0x1
    return v0
.end method
