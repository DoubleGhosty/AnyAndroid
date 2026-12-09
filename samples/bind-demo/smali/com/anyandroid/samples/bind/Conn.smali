# Équivalent Java :
#
#   public class Conn implements ServiceConnection {
#     final String label;
#     final MainActivity activity;
#     Conn(String label, MainActivity activity) { this.label = label; this.activity = activity; }
#
#     @Override public void onServiceConnected(ComponentName name, IBinder binder) {
#       System.out.println("connexion " + label + " : " + name.getClassName() + ", "
#           + binder.getInterfaceDescriptor());
#       activity.connected(this);
#     }
#     @Override public void onServiceDisconnected(ComponentName name) {
#       System.out.println("déconnexion " + label);
#     }
#   }

.class public Lcom/anyandroid/samples/bind/Conn;
.super Ljava/lang/Object;
.implements Landroid/content/ServiceConnection;
.source "Conn.java"

.field final label:Ljava/lang/String;
.field final activity:Lcom/anyandroid/samples/bind/MainActivity;

.method constructor <init>(Ljava/lang/String;Lcom/anyandroid/samples/bind/MainActivity;)V
    .registers 3
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    iput-object p1, p0, Lcom/anyandroid/samples/bind/Conn;->label:Ljava/lang/String;
    iput-object p2, p0, Lcom/anyandroid/samples/bind/Conn;->activity:Lcom/anyandroid/samples/bind/MainActivity;
    return-void
.end method

.method public onServiceConnected(Landroid/content/ComponentName;Landroid/os/IBinder;)V
    .registers 6
    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    const-string v1, "connexion "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    iget-object v1, p0, Lcom/anyandroid/samples/bind/Conn;->label:Ljava/lang/String;
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const-string v1, " : "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {p1}, Landroid/content/ComponentName;->getClassName()Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const-string v1, ", "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-interface {p2}, Landroid/os/IBinder;->getInterfaceDescriptor()Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    sget-object v1, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v2
    invoke-virtual {v1, v2}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    iget-object v1, p0, Lcom/anyandroid/samples/bind/Conn;->activity:Lcom/anyandroid/samples/bind/MainActivity;
    invoke-virtual {v1, p0}, Lcom/anyandroid/samples/bind/MainActivity;->connected(Lcom/anyandroid/samples/bind/Conn;)V
    return-void
.end method

.method public onServiceDisconnected(Landroid/content/ComponentName;)V
    .registers 5
    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    const-string v1, "déconnexion "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    iget-object v1, p0, Lcom/anyandroid/samples/bind/Conn;->label:Ljava/lang/String;
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    sget-object v1, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v2
    invoke-virtual {v1, v2}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method
