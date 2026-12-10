# Équivalent Java :
#
#   public class MainActivity extends Activity {
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       TextView t = new TextView(this);
#       t.setText("Tâches planifiées");
#       setContentView(t);
#       DemoJobService.schedule(this, 1);   // la chaîne : chaque tâche planifie la suivante
#     }
#   }

.class public Lcom/anyandroid/samples/jobs/MainActivity;
.super Landroid/app/Activity;
.source "MainActivity.java"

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
    const-string v1, "Tâches planifiées"
    invoke-virtual {v0, v1}, Landroid/widget/TextView;->setText(Ljava/lang/CharSequence;)V
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/jobs/MainActivity;->setContentView(Landroid/view/View;)V
    const/4 v0, 0x1
    invoke-static {p0, v0}, Lcom/anyandroid/samples/jobs/DemoJobService;->schedule(Landroid/content/Context;I)V
    return-void
.end method
