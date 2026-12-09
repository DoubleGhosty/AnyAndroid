# Équivalent Java :
#
#   public class Callback implements AccountManagerCallback<Bundle> {
#     final int step;
#     final MainActivity activity;
#     Callback(int step, MainActivity activity) { this.step = step; this.activity = activity; }
#
#     @Override public void run(AccountManagerFuture<Bundle> future) {
#       try {
#         activity.step(step, future.getResult());
#       } catch (Exception e) {
#         System.out.println("erreur " + step + " : " + e);
#       }
#     }
#   }

.class public Lcom/anyandroid/samples/accounts/Callback;
.super Ljava/lang/Object;
.implements Landroid/accounts/AccountManagerCallback;
.source "Callback.java"

.field final step:I
.field final activity:Lcom/anyandroid/samples/accounts/MainActivity;

.method constructor <init>(ILcom/anyandroid/samples/accounts/MainActivity;)V
    .registers 3
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    iput p1, p0, Lcom/anyandroid/samples/accounts/Callback;->step:I
    iput-object p2, p0, Lcom/anyandroid/samples/accounts/Callback;->activity:Lcom/anyandroid/samples/accounts/MainActivity;
    return-void
.end method

.method public run(Landroid/accounts/AccountManagerFuture;)V
    .registers 6
    iget v0, p0, Lcom/anyandroid/samples/accounts/Callback;->step:I
    :try_start
    invoke-interface {p1}, Landroid/accounts/AccountManagerFuture;->getResult()Ljava/lang/Object;
    move-result-object v1
    check-cast v1, Landroid/os/Bundle;
    iget-object v2, p0, Lcom/anyandroid/samples/accounts/Callback;->activity:Lcom/anyandroid/samples/accounts/MainActivity;
    invoke-virtual {v2, v0, v1}, Lcom/anyandroid/samples/accounts/MainActivity;->step(ILandroid/os/Bundle;)V
    :try_end
    .catch Ljava/lang/Exception; {:try_start .. :try_end} :failed
    return-void
    :failed
    move-exception v1
    new-instance v2, Ljava/lang/StringBuilder;
    invoke-direct {v2}, Ljava/lang/StringBuilder;-><init>()V
    const-string v3, "erreur "
    invoke-virtual {v2, v3}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v2, v0}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v3, " : "
    invoke-virtual {v2, v3}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v2, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/Object;)Ljava/lang/StringBuilder;
    sget-object v3, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v2}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v2
    invoke-virtual {v3, v2}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method
