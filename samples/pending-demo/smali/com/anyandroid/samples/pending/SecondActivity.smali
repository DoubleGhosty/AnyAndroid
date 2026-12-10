# Équivalent Java :
#
#   public class SecondActivity extends Activity {
#     @Override protected void onResume() {
#       super.onResume();
#       int n = getIntent().getIntExtra("n", 0);
#       System.out.println("SecondActivity ouverte par l'intention différée " + n);
#       if (n == 3) setResult(RESULT_OK, new Intent().putExtra("réponse", "différée"));
#       finish();
#     }
#   }

.class public Lcom/anyandroid/samples/pending/SecondActivity;
.super Landroid/app/Activity;
.source "SecondActivity.java"

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method protected onResume()V
    .registers 6
    invoke-super {p0}, Landroid/app/Activity;->onResume()V
    invoke-virtual {p0}, Lcom/anyandroid/samples/pending/SecondActivity;->getIntent()Landroid/content/Intent;
    move-result-object v0
    const-string v1, "n"
    const/4 v2, 0x0
    invoke-virtual {v0, v1, v2}, Landroid/content/Intent;->getIntExtra(Ljava/lang/String;I)I
    move-result v0
    new-instance v1, Ljava/lang/StringBuilder;
    invoke-direct {v1}, Ljava/lang/StringBuilder;-><init>()V
    const-string v2, "SecondActivity ouverte par l'intention différée "
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v1, v0}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    sget-object v2, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v2, v1}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    const/4 v1, 0x3
    if-ne v0, v1, :done
    new-instance v1, Landroid/content/Intent;
    invoke-direct {v1}, Landroid/content/Intent;-><init>()V
    const-string v2, "réponse"
    const-string v3, "différée"
    invoke-virtual {v1, v2, v3}, Landroid/content/Intent;->putExtra(Ljava/lang/String;Ljava/lang/String;)Landroid/content/Intent;
    const/4 v2, -0x1
    invoke-virtual {p0, v2, v1}, Lcom/anyandroid/samples/pending/SecondActivity;->setResult(ILandroid/content/Intent;)V
    :done
    invoke-virtual {p0}, Lcom/anyandroid/samples/pending/SecondActivity;->finish()V
    return-void
.end method
