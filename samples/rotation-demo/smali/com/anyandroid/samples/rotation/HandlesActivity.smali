# Équivalent Java :
#
#   // android:configChanges="orientation|screenSize|screenLayout|smallestScreenSize" : pas relancée.
#   public class HandlesActivity extends Activity {
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       Util.log("HandlesActivity.onCreate : " + Util.describe(this, getResources().getConfiguration()));
#       Util.show(this, "Gère la rotation", LandscapeActivity.class);
#     }
#
#     @Override public void onConfigurationChanged(Configuration c) {
#       super.onConfigurationChanged(c);
#       Util.log("HandlesActivity.onConfigurationChanged : " + Util.describe(this, c));
#     }
#   }

.class public Lcom/anyandroid/samples/rotation/HandlesActivity;
.super Landroid/app/Activity;
.source "HandlesActivity.java"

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
    const-string v1, "HandlesActivity.onCreate : "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {p0}, Lcom/anyandroid/samples/rotation/HandlesActivity;->getResources()Landroid/content/res/Resources;
    move-result-object v1
    invoke-virtual {v1}, Landroid/content/res/Resources;->getConfiguration()Landroid/content/res/Configuration;
    move-result-object v1
    invoke-static {p0, v1}, Lcom/anyandroid/samples/rotation/Util;->describe(Landroid/app/Activity;Landroid/content/res/Configuration;)Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-static {v0}, Lcom/anyandroid/samples/rotation/Util;->log(Ljava/lang/String;)V
    const-string v0, "Gère la rotation"
    const-class v1, Lcom/anyandroid/samples/rotation/LandscapeActivity;
    invoke-static {p0, v0, v1}, Lcom/anyandroid/samples/rotation/Util;->show(Landroid/app/Activity;Ljava/lang/String;Ljava/lang/Class;)V
    return-void
.end method

.method public onConfigurationChanged(Landroid/content/res/Configuration;)V
    .registers 5
    invoke-super {p0, p1}, Landroid/app/Activity;->onConfigurationChanged(Landroid/content/res/Configuration;)V
    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    const-string v1, "HandlesActivity.onConfigurationChanged : "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-static {p0, p1}, Lcom/anyandroid/samples/rotation/Util;->describe(Landroid/app/Activity;Landroid/content/res/Configuration;)Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-static {v0}, Lcom/anyandroid/samples/rotation/Util;->log(Ljava/lang/String;)V
    return-void
.end method
