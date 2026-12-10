# Équivalent Java :
#
#   public class MainActivity extends Activity {   // ni configChanges ni orientation : relancée
#     int relaunches;
#
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       relaunches = state == null ? 0 : state.getInt("relances");
#       Util.log("MainActivity.onCreate : " + Util.describe(this, getResources().getConfiguration())
#           + ", relances " + relaunches);
#       Util.show(this, "Principale", HandlesActivity.class);
#     }
#
#     @Override protected void onSaveInstanceState(Bundle out) {
#       super.onSaveInstanceState(out);
#       out.putInt("relances", relaunches + 1);
#     }
#
#     @Override protected void onDestroy() {
#       super.onDestroy();
#       Util.log("MainActivity.onDestroy");
#     }
#   }

.class public Lcom/anyandroid/samples/rotation/MainActivity;
.super Landroid/app/Activity;
.source "MainActivity.java"

.field relaunches:I

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 6
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    const/4 v0, 0x0
    if-eqz p1, :store
    const-string v1, "relances"
    invoke-virtual {p1, v1}, Landroid/os/Bundle;->getInt(Ljava/lang/String;)I
    move-result v0
    :store
    iput v0, p0, Lcom/anyandroid/samples/rotation/MainActivity;->relaunches:I
    new-instance v1, Ljava/lang/StringBuilder;
    invoke-direct {v1}, Ljava/lang/StringBuilder;-><init>()V
    const-string v2, "MainActivity.onCreate : "
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {p0}, Lcom/anyandroid/samples/rotation/MainActivity;->getResources()Landroid/content/res/Resources;
    move-result-object v2
    invoke-virtual {v2}, Landroid/content/res/Resources;->getConfiguration()Landroid/content/res/Configuration;
    move-result-object v2
    invoke-static {p0, v2}, Lcom/anyandroid/samples/rotation/Util;->describe(Landroid/app/Activity;Landroid/content/res/Configuration;)Ljava/lang/String;
    move-result-object v2
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const-string v2, ", relances "
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v1, v0}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v1
    invoke-static {v1}, Lcom/anyandroid/samples/rotation/Util;->log(Ljava/lang/String;)V
    const-string v1, "Principale"
    const-class v2, Lcom/anyandroid/samples/rotation/HandlesActivity;
    invoke-static {p0, v1, v2}, Lcom/anyandroid/samples/rotation/Util;->show(Landroid/app/Activity;Ljava/lang/String;Ljava/lang/Class;)V
    return-void
.end method

.method protected onSaveInstanceState(Landroid/os/Bundle;)V
    .registers 4
    invoke-super {p0, p1}, Landroid/app/Activity;->onSaveInstanceState(Landroid/os/Bundle;)V
    iget v0, p0, Lcom/anyandroid/samples/rotation/MainActivity;->relaunches:I
    add-int/lit8 v0, v0, 0x1
    const-string v1, "relances"
    invoke-virtual {p1, v1, v0}, Landroid/os/Bundle;->putInt(Ljava/lang/String;I)V
    return-void
.end method

.method protected onDestroy()V
    .registers 2
    invoke-super {p0}, Landroid/app/Activity;->onDestroy()V
    const-string v0, "MainActivity.onDestroy"
    invoke-static {v0}, Lcom/anyandroid/samples/rotation/Util;->log(Ljava/lang/String;)V
    return-void
.end method
