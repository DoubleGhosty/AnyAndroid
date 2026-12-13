# Équivalent Java :
#
#   public class Release implements Runnable {
#     final CountDownLatch latch;
#     Release(CountDownLatch latch) { this.latch = latch; }
#     @Override public void run() {
#       System.out.println("distant : message servi par le fil principal");
#       latch.countDown();
#     }
#   }
.class public Lcom/anyandroid/samples/bind/Release;
.super Ljava/lang/Object;
.implements Ljava/lang/Runnable;
.source "Release.java"

.field final latch:Ljava/util/concurrent/CountDownLatch;

.method constructor <init>(Ljava/util/concurrent/CountDownLatch;)V
    .registers 2
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    iput-object p1, p0, Lcom/anyandroid/samples/bind/Release;->latch:Ljava/util/concurrent/CountDownLatch;
    return-void
.end method

.method public run()V
    .registers 3
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    const-string v1, "distant : message servi par le fil principal"
    invoke-virtual {v0, v1}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    iget-object v0, p0, Lcom/anyandroid/samples/bind/Release;->latch:Ljava/util/concurrent/CountDownLatch;
    invoke-virtual {v0}, Ljava/util/concurrent/CountDownLatch;->countDown()V
    return-void
.end method
