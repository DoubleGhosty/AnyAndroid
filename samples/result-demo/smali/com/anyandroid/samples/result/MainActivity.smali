# Équivalent Java :
#
#   public class MainActivity extends Activity {
#     boolean started;
#
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       TextView text = new TextView(this);
#       text.setText("Résultats");
#       setContentView(text);
#     }
#
#     @Override protected void onResume() {
#       super.onResume();
#       if (!started) {
#         started = true;
#         ask("ok", 42);
#       }
#     }
#
#     void ask(String mode, int requestCode) {
#       startActivityForResult(new Intent(this, DetailActivity.class).putExtra("mode", mode), requestCode);
#     }
#
#     @Override protected void onActivityResult(int requestCode, int resultCode, Intent data) {
#       super.onActivityResult(requestCode, resultCode, data);
#       System.out.println("résultat " + requestCode + " : code " + resultCode + ", réponse "
#           + (data == null ? "(aucune donnée)" : data.getStringExtra("réponse")));
#       if (requestCode == 42) ask("annule", 7);
#     }
#   }

.class public Lcom/anyandroid/samples/result/MainActivity;
.super Landroid/app/Activity;
.source "MainActivity.java"

.field started:Z

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 4
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    new-instance v0, Landroid/widget/TextView;
    invoke-direct {v0, p0}, Landroid/widget/TextView;-><init>(Landroid/content/Context;)V
    const-string v1, "Résultats"
    invoke-virtual {v0, v1}, Landroid/widget/TextView;->setText(Ljava/lang/CharSequence;)V
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/result/MainActivity;->setContentView(Landroid/view/View;)V
    return-void
.end method

.method protected onResume()V
    .registers 3
    invoke-super {p0}, Landroid/app/Activity;->onResume()V
    iget-boolean v0, p0, Lcom/anyandroid/samples/result/MainActivity;->started:Z
    if-nez v0, :done
    const/4 v0, 0x1
    iput-boolean v0, p0, Lcom/anyandroid/samples/result/MainActivity;->started:Z
    const-string v0, "ok"
    const/16 v1, 0x2a
    invoke-virtual {p0, v0, v1}, Lcom/anyandroid/samples/result/MainActivity;->ask(Ljava/lang/String;I)V
    :done
    return-void
.end method

.method ask(Ljava/lang/String;I)V
    .registers 6
    new-instance v0, Landroid/content/Intent;
    const-class v1, Lcom/anyandroid/samples/result/DetailActivity;
    invoke-direct {v0, p0, v1}, Landroid/content/Intent;-><init>(Landroid/content/Context;Ljava/lang/Class;)V
    const-string v1, "mode"
    invoke-virtual {v0, v1, p1}, Landroid/content/Intent;->putExtra(Ljava/lang/String;Ljava/lang/String;)Landroid/content/Intent;
    invoke-virtual {p0, v0, p2}, Lcom/anyandroid/samples/result/MainActivity;->startActivityForResult(Landroid/content/Intent;I)V
    return-void
.end method

.method protected onActivityResult(IILandroid/content/Intent;)V
    .registers 8
    invoke-super {p0, p1, p2, p3}, Landroid/app/Activity;->onActivityResult(IILandroid/content/Intent;)V
    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    const-string v1, "résultat "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0, p1}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v1, " : code "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0, p2}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v1, ", réponse "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    if-nez p3, :has_data
    const-string v1, "(aucune donnée)"
    goto :append
    :has_data
    const-string v1, "réponse"
    invoke-virtual {p3, v1}, Landroid/content/Intent;->getStringExtra(Ljava/lang/String;)Ljava/lang/String;
    move-result-object v1
    :append
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    sget-object v1, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v2
    invoke-virtual {v1, v2}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    const/16 v0, 0x2a
    if-ne p1, v0, :end
    const-string v0, "annule"
    const/4 v1, 0x7
    invoke-virtual {p0, v0, v1}, Lcom/anyandroid/samples/result/MainActivity;->ask(Ljava/lang/String;I)V
    :end
    return-void
.end method
