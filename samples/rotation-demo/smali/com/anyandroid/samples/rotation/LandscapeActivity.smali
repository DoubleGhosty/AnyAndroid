# Équivalent Java :
#
#   // android:screenOrientation="landscape" : l'écran tourne avant son lancement.
#   public class LandscapeActivity extends Activity {
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       Util.log("LandscapeActivity.onCreate : " + Util.describe(this, getResources().getConfiguration()));
#       Util.show(this, "Paysage", null);
#     }
#   }

.class public Lcom/anyandroid/samples/rotation/LandscapeActivity;
.super Landroid/app/Activity;
.source "LandscapeActivity.java"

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
    const-string v1, "LandscapeActivity.onCreate : "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {p0}, Lcom/anyandroid/samples/rotation/LandscapeActivity;->getResources()Landroid/content/res/Resources;
    move-result-object v1
    invoke-virtual {v1}, Landroid/content/res/Resources;->getConfiguration()Landroid/content/res/Configuration;
    move-result-object v1
    invoke-static {p0, v1}, Lcom/anyandroid/samples/rotation/Util;->describe(Landroid/app/Activity;Landroid/content/res/Configuration;)Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-static {v0}, Lcom/anyandroid/samples/rotation/Util;->log(Ljava/lang/String;)V
    const-string v0, "Paysage"
    const/4 v1, 0x0
    invoke-static {p0, v0, v1}, Lcom/anyandroid/samples/rotation/Util;->show(Landroid/app/Activity;Ljava/lang/String;Ljava/lang/Class;)V
    return-void
.end method
