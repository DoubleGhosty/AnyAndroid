# An activity that RecognitionProbe uses: it gives itself, then what ACTION_RECOGNIZE_SPEECH answers.
.class public Lcom/anyandroid/samples/recognition/MainActivity;
.super Landroid/app/Activity;

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 2
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    invoke-static {p0}, Laa/host/RecognitionProbe;->created(Landroid/app/Activity;)V
    return-void
.end method

.method protected onActivityResult(IILandroid/content/Intent;)V
    .registers 4
    invoke-super {p0, p1, p2, p3}, Landroid/app/Activity;->onActivityResult(IILandroid/content/Intent;)V
    invoke-static {p2, p3}, Laa/host/RecognitionProbe;->answered(ILandroid/content/Intent;)V
    return-void
.end method
