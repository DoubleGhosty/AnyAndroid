# Équivalent Java :
#
#   // Une activité du processus « :remote » (android:process) : lancée dans ce processus, sa
#   // fenêtre composée par le premier, ses entrées venues de son répartiteur (ADR-012 M2).
#   public class RemoteActivity extends Activity implements View.OnClickListener {
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       TextView text = new TextView(this);
#       text.setText("activité de :remote");
#       text.setBackgroundColor(0xFFEF6C00);
#       text.setOnClickListener(this);
#       setContentView(text);
#       System.out.println("distant : RemoteActivity créée dans " + Application.getProcessName());
#     }
#     @Override public void onClick(View v) {
#       v.setBackgroundColor(0xFF6A1B9A);
#       System.out.println("distant : RemoteActivity touchée dans " + Application.getProcessName());
#     }
#   }
.class public Lcom/anyandroid/samples/bind/RemoteActivity;
.super Landroid/app/Activity;
.implements Landroid/view/View$OnClickListener;
.source "RemoteActivity.java"

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method private static say(Ljava/lang/String;)V
    .registers 4
    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    invoke-virtual {v0, p0}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-static {}, Landroid/app/Application;->getProcessName()Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    sget-object v1, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v1, v0}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 4
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    new-instance v0, Landroid/widget/TextView;
    invoke-direct {v0, p0}, Landroid/widget/TextView;-><init>(Landroid/content/Context;)V
    const-string v1, "activité de :remote"
    invoke-virtual {v0, v1}, Landroid/widget/TextView;->setText(Ljava/lang/CharSequence;)V
    const v1, -0x109400
    invoke-virtual {v0, v1}, Landroid/view/View;->setBackgroundColor(I)V
    invoke-virtual {v0, p0}, Landroid/view/View;->setOnClickListener(Landroid/view/View$OnClickListener;)V
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/bind/RemoteActivity;->setContentView(Landroid/view/View;)V
    const-string v1, "distant : RemoteActivity créée dans "
    invoke-static {v1}, Lcom/anyandroid/samples/bind/RemoteActivity;->say(Ljava/lang/String;)V
    return-void
.end method

.method public onClick(Landroid/view/View;)V
    .registers 3
    const v0, -0x95e466
    invoke-virtual {p1, v0}, Landroid/view/View;->setBackgroundColor(I)V
    const-string v0, "distant : RemoteActivity touchée dans "
    invoke-static {v0}, Lcom/anyandroid/samples/bind/RemoteActivity;->say(Ljava/lang/String;)V
    return-void
.end method
