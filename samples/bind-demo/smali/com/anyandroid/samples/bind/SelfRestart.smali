# Équivalent Java :
#
#   // Tue son processus à sa première création, comme une application qui se relance (GmsCore
#   // quand ses modules changent) ; recréée dans un nouveau processus, elle s'affiche (M2e).
#   public class SelfRestart extends Activity {
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       File mark = new File(getFilesDir(), "relance");
#       if (!mark.exists()) {
#         try { mark.createNewFile(); } catch (IOException e) { throw new RuntimeException(e); }
#         System.out.println("principal : fin du processus demandée (pid " + Process.myPid() + ")");
#         Process.killProcess(Process.myPid());
#         return;
#       }
#       TextView text = new TextView(this);
#       text.setText("relancée");
#       text.setBackgroundColor(0xFF00838F);
#       setContentView(text);
#       System.out.println("principal : processus relancé, activité recréée");
#     }
#   }
.class public Lcom/anyandroid/samples/bind/SelfRestart;
.super Landroid/app/Activity;
.source "SelfRestart.java"

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 6
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    new-instance v0, Ljava/io/File;
    invoke-virtual {p0}, Lcom/anyandroid/samples/bind/SelfRestart;->getFilesDir()Ljava/io/File;
    move-result-object v1
    const-string v2, "relance"
    invoke-direct {v0, v1, v2}, Ljava/io/File;-><init>(Ljava/io/File;Ljava/lang/String;)V
    invoke-virtual {v0}, Ljava/io/File;->exists()Z
    move-result v1
    if-nez v1, :again
    invoke-virtual {v0}, Ljava/io/File;->createNewFile()Z
    new-instance v1, Ljava/lang/StringBuilder;
    invoke-direct {v1}, Ljava/lang/StringBuilder;-><init>()V
    const-string v2, "principal : fin du processus demandée (pid "
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-static {}, Landroid/os/Process;->myPid()I
    move-result v2
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v2, ")"
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v1
    sget-object v2, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v2, v1}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    invoke-static {}, Landroid/os/Process;->myPid()I
    move-result v1
    invoke-static {v1}, Landroid/os/Process;->killProcess(I)V
    return-void
    :again
    new-instance v0, Landroid/widget/TextView;
    invoke-direct {v0, p0}, Landroid/widget/TextView;-><init>(Landroid/content/Context;)V
    const-string v1, "relancée"
    invoke-virtual {v0, v1}, Landroid/widget/TextView;->setText(Ljava/lang/CharSequence;)V
    const v1, -0xff7c71
    invoke-virtual {v0, v1}, Landroid/view/View;->setBackgroundColor(I)V
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/bind/SelfRestart;->setContentView(Landroid/view/View;)V
    const-string v1, "principal : processus relancé, activité recréée"
    sget-object v2, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v2, v1}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method
