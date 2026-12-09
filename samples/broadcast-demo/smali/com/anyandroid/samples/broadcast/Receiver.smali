# Équivalent Java :
#
#   public class Receiver extends BroadcastReceiver {
#     private final String name;
#     public Receiver() { this("manifeste"); }  // le récepteur du manifeste
#     public Receiver(String name) { this.name = name; }
#
#     @Override public void onReceive(Context context, Intent intent) {
#       StringBuilder line = new StringBuilder().append(name).append(" : ").append(intent.getAction());
#       if (intent.getPackage() == null) line.append(" (implicite)");
#       line.append(" ; données ").append(getResultData());
#       if (isOrderedBroadcast()) {
#         line.append(" (ordonnée)");
#         setResultData(getResultData() + " > " + name);
#       }
#       System.out.println(line.toString());
#     }
#   }

.class public Lcom/anyandroid/samples/broadcast/Receiver;
.super Landroid/content/BroadcastReceiver;
.source "Receiver.java"

.field private final name:Ljava/lang/String;

.method public constructor <init>()V
    .registers 2
    const-string v0, "manifeste"
    invoke-direct {p0, v0}, Lcom/anyandroid/samples/broadcast/Receiver;-><init>(Ljava/lang/String;)V
    return-void
.end method

.method public constructor <init>(Ljava/lang/String;)V
    .registers 2
    invoke-direct {p0}, Landroid/content/BroadcastReceiver;-><init>()V
    iput-object p1, p0, Lcom/anyandroid/samples/broadcast/Receiver;->name:Ljava/lang/String;
    return-void
.end method

.method public onReceive(Landroid/content/Context;Landroid/content/Intent;)V
    .registers 7
    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    iget-object v1, p0, Lcom/anyandroid/samples/broadcast/Receiver;->name:Ljava/lang/String;
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const-string v1, " : "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {p2}, Landroid/content/Intent;->getAction()Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {p2}, Landroid/content/Intent;->getPackage()Ljava/lang/String;
    move-result-object v1
    if-nez v1, :explicit
    const-string v1, " (implicite)"
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    :explicit
    const-string v1, " ; données "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {p0}, Landroid/content/BroadcastReceiver;->getResultData()Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {p0}, Landroid/content/BroadcastReceiver;->isOrderedBroadcast()Z
    move-result v2
    if-eqz v2, :print
    const-string v1, " (ordonnée)"
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    new-instance v3, Ljava/lang/StringBuilder;
    invoke-direct {v3}, Ljava/lang/StringBuilder;-><init>()V
    invoke-virtual {p0}, Landroid/content/BroadcastReceiver;->getResultData()Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v3, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const-string v1, " > "
    invoke-virtual {v3, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    iget-object v1, p0, Lcom/anyandroid/samples/broadcast/Receiver;->name:Ljava/lang/String;
    invoke-virtual {v3, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v3}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v1
    invoke-virtual {p0, v1}, Landroid/content/BroadcastReceiver;->setResultData(Ljava/lang/String;)V
    :print
    sget-object v1, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v2
    invoke-virtual {v1, v2}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method
