# The process ends at once, its camera open.
#
#   public class EndReceiver extends BroadcastReceiver {
#     @Override public void onReceive(Context context, Intent intent) {
#       Process.killProcess(Process.myPid());
#     }
#   }
.class public Lcom/anyandroid/samples/camera/EndReceiver;
.super Landroid/content/BroadcastReceiver;

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/content/BroadcastReceiver;-><init>()V
    return-void
.end method

.method public onReceive(Landroid/content/Context;Landroid/content/Intent;)V
    .registers 4
    invoke-static {}, Landroid/os/Process;->myPid()I
    move-result v0
    invoke-static {v0}, Landroid/os/Process;->killProcess(I)V
    return-void
.end method
