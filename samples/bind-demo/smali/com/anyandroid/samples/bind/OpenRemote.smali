# Équivalent Java :
#
#   // Dans le premier processus : lance l'activité du processus « :remote » (ADR-012 M2c).
#   public class OpenRemote extends Activity {
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       System.out.println("principal : ouverture de RemoteActivity depuis " + Application.getProcessName());
#       startActivity(new Intent(this, RemoteActivity.class));
#     }
#   }
.class public Lcom/anyandroid/samples/bind/OpenRemote;
.super Landroid/app/Activity;
.source "OpenRemote.java"

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 5
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    const-string v1, "principal : ouverture de RemoteActivity depuis "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-static {}, Landroid/app/Application;->getProcessName()Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    sget-object v1, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v1, v0}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    new-instance v0, Landroid/content/Intent;
    const-class v1, Lcom/anyandroid/samples/bind/RemoteActivity;
    invoke-direct {v0, p0, v1}, Landroid/content/Intent;-><init>(Landroid/content/Context;Ljava/lang/Class;)V
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/bind/OpenRemote;->startActivity(Landroid/content/Intent;)V
    return-void
.end method
