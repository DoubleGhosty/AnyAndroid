# Équivalent Java :
#
#   public class DetailActivity extends Activity {
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       if ("ok".equals(getIntent().getStringExtra("mode"))) {
#         setResult(RESULT_OK, new Intent().putExtra("réponse", "bonjour"));
#       }
#       finish();  // sans setResult : RESULT_CANCELED, sans données
#     }
#   }

.class public Lcom/anyandroid/samples/result/DetailActivity;
.super Landroid/app/Activity;
.source "DetailActivity.java"

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 5
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    invoke-virtual {p0}, Lcom/anyandroid/samples/result/DetailActivity;->getIntent()Landroid/content/Intent;
    move-result-object v0
    const-string v1, "mode"
    invoke-virtual {v0, v1}, Landroid/content/Intent;->getStringExtra(Ljava/lang/String;)Ljava/lang/String;
    move-result-object v0
    const-string v1, "ok"
    invoke-virtual {v1, v0}, Ljava/lang/String;->equals(Ljava/lang/Object;)Z
    move-result v0
    if-eqz v0, :done
    new-instance v0, Landroid/content/Intent;
    invoke-direct {v0}, Landroid/content/Intent;-><init>()V
    const-string v1, "réponse"
    const-string v2, "bonjour"
    invoke-virtual {v0, v1, v2}, Landroid/content/Intent;->putExtra(Ljava/lang/String;Ljava/lang/String;)Landroid/content/Intent;
    const/4 v1, -0x1
    invoke-virtual {p0, v1, v0}, Lcom/anyandroid/samples/result/DetailActivity;->setResult(ILandroid/content/Intent;)V
    :done
    invoke-virtual {p0}, Lcom/anyandroid/samples/result/DetailActivity;->finish()V
    return-void
.end method
