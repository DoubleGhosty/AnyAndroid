# Le sondage du flux : rappelle activity.poll() toutes les 50 ms jusqu'à ce qu'il rende true.

.class final Lcom/anyandroid/samples/sound/Poll;
.super Ljava/lang/Object;
.implements Ljava/lang/Runnable;
.source "MainActivity.java"

.field private final activity:Lcom/anyandroid/samples/sound/MainActivity;
.field private final handler:Landroid/os/Handler;

.method constructor <init>(Lcom/anyandroid/samples/sound/MainActivity;Landroid/os/Handler;)V
    .registers 3
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    iput-object p1, p0, Lcom/anyandroid/samples/sound/Poll;->activity:Lcom/anyandroid/samples/sound/MainActivity;
    iput-object p2, p0, Lcom/anyandroid/samples/sound/Poll;->handler:Landroid/os/Handler;
    return-void
.end method

.method public run()V
    .registers 5
    iget-object v0, p0, Lcom/anyandroid/samples/sound/Poll;->activity:Lcom/anyandroid/samples/sound/MainActivity;
    invoke-virtual {v0}, Lcom/anyandroid/samples/sound/MainActivity;->poll()Z
    move-result v0
    if-nez v0, :done
    iget-object v0, p0, Lcom/anyandroid/samples/sound/Poll;->handler:Landroid/os/Handler;
    const-wide/16 v1, 0x32
    invoke-virtual {v0, p0, v1, v2}, Landroid/os/Handler;->postDelayed(Ljava/lang/Runnable;J)Z
    :done
    return-void
.end method
