# Équivalent Java :
#
#   public class ThirdActivity extends Activity {
#     @Override protected void onResume() {
#       super.onResume();
#       System.out.println("ThirdActivity, sous SecondActivity dans getActivities");
#       finish();
#     }
#   }

.class public Lcom/anyandroid/samples/pending/ThirdActivity;
.super Landroid/app/Activity;
.source "ThirdActivity.java"

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method protected onResume()V
    .registers 3
    invoke-super {p0}, Landroid/app/Activity;->onResume()V
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    const-string v1, "ThirdActivity, sous SecondActivity dans getActivities"
    invoke-virtual {v0, v1}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    invoke-virtual {p0}, Lcom/anyandroid/samples/pending/ThirdActivity;->finish()V
    return-void
.end method
