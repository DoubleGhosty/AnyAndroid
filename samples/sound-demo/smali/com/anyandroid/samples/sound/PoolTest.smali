# Équivalent Java : SoundPool sur un vrai son de l'image système.
#
#   final class PoolTest implements SoundPool.OnLoadCompleteListener, Runnable {
#     SoundPool pool;
#     Handler handler = new Handler(Looper.getMainLooper());
#
#     void run0() {
#       pool = new SoundPool.Builder().setMaxStreams(1).setAudioAttributes(
#           new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_GAME).build()).build();
#       pool.setOnLoadCompleteListener(this);
#       pool.load("/system/product/media/audio/ui/Effect_Tick.ogg", 1);
#     }
#
#     @Override public void onLoadComplete(SoundPool p, int id, int status) {
#       log("son " + id + " chargé, état " + status);
#       if (id == 1) {
#         log("flux " + p.play(1, 1f, 1f, 1, 0, 2f));        // double vitesse
#         log("flux refusé " + p.play(1, 1f, 1f, 0, 0, 1f)); // un seul flux, priorité inférieure
#         handler.postDelayed(this, 500);                    // après la fin du son
#       } else {
#         p.release();
#         log("fin du SoundPool");
#         new Mp3Test().run0();   // puis un MP3
#       }
#     }
#
#     @Override public void run() {
#       pool.load("/system/build.prop", 1);                  // pas du son : état non nul
#     }
#   }

.class final Lcom/anyandroid/samples/sound/PoolTest;
.super Ljava/lang/Object;
.implements Landroid/media/SoundPool$OnLoadCompleteListener;
.implements Ljava/lang/Runnable;
.source "PoolTest.java"

.field pool:Landroid/media/SoundPool;
.field handler:Landroid/os/Handler;

.method constructor <init>()V
    .registers 3
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    new-instance v0, Landroid/os/Handler;
    invoke-static {}, Landroid/os/Looper;->getMainLooper()Landroid/os/Looper;
    move-result-object v1
    invoke-direct {v0, v1}, Landroid/os/Handler;-><init>(Landroid/os/Looper;)V
    iput-object v0, p0, Lcom/anyandroid/samples/sound/PoolTest;->handler:Landroid/os/Handler;
    return-void
.end method

.method static log(Ljava/lang/String;)V
    .registers 2
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v0, p0}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method

.method run0()V
    .registers 5
    new-instance v0, Landroid/media/AudioAttributes$Builder;
    invoke-direct {v0}, Landroid/media/AudioAttributes$Builder;-><init>()V
    const/16 v1, 0xe
    invoke-virtual {v0, v1}, Landroid/media/AudioAttributes$Builder;->setUsage(I)Landroid/media/AudioAttributes$Builder;
    move-result-object v0
    invoke-virtual {v0}, Landroid/media/AudioAttributes$Builder;->build()Landroid/media/AudioAttributes;
    move-result-object v0
    new-instance v1, Landroid/media/SoundPool$Builder;
    invoke-direct {v1}, Landroid/media/SoundPool$Builder;-><init>()V
    const/4 v2, 0x1
    invoke-virtual {v1, v2}, Landroid/media/SoundPool$Builder;->setMaxStreams(I)Landroid/media/SoundPool$Builder;
    move-result-object v1
    invoke-virtual {v1, v0}, Landroid/media/SoundPool$Builder;->setAudioAttributes(Landroid/media/AudioAttributes;)Landroid/media/SoundPool$Builder;
    move-result-object v1
    invoke-virtual {v1}, Landroid/media/SoundPool$Builder;->build()Landroid/media/SoundPool;
    move-result-object v1
    iput-object v1, p0, Lcom/anyandroid/samples/sound/PoolTest;->pool:Landroid/media/SoundPool;
    invoke-virtual {v1, p0}, Landroid/media/SoundPool;->setOnLoadCompleteListener(Landroid/media/SoundPool$OnLoadCompleteListener;)V
    const-string v0, "/system/product/media/audio/ui/Effect_Tick.ogg"
    invoke-virtual {v1, v0, v2}, Landroid/media/SoundPool;->load(Ljava/lang/String;I)I
    return-void
.end method

.method public onLoadComplete(Landroid/media/SoundPool;II)V
    .registers 12
    new-instance v0, Ljava/lang/StringBuilder;
    const-string v1, "son "
    invoke-direct {v0, v1}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-virtual {v0, p2}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v1, " charg\u00e9, \u00e9tat "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0, p3}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-static {v0}, Lcom/anyandroid/samples/sound/PoolTest;->log(Ljava/lang/String;)V
    const/4 v0, 0x1
    if-ne p2, v0, :other
    # flux à double vitesse, priorité 1
    const/4 v2, 0x1
    const/high16 v3, 0x3f800000
    const/high16 v4, 0x3f800000
    const/4 v5, 0x1
    const/4 v6, 0x0
    const/high16 v7, 0x40000000
    move-object v1, p1
    invoke-virtual/range {v1 .. v7}, Landroid/media/SoundPool;->play(IFFIIF)I
    move-result v0
    new-instance v1, Ljava/lang/StringBuilder;
    const-string v2, "flux "
    invoke-direct {v1, v2}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-virtual {v1, v0}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v1
    invoke-static {v1}, Lcom/anyandroid/samples/sound/PoolTest;->log(Ljava/lang/String;)V
    # un second flux de priorité 0 : refusé
    const/4 v2, 0x1
    const/high16 v3, 0x3f800000
    const/high16 v4, 0x3f800000
    const/4 v5, 0x0
    const/4 v6, 0x0
    const/high16 v7, 0x3f800000
    move-object v1, p1
    invoke-virtual/range {v1 .. v7}, Landroid/media/SoundPool;->play(IFFIIF)I
    move-result v0
    new-instance v1, Ljava/lang/StringBuilder;
    const-string v2, "flux refus\u00e9 "
    invoke-direct {v1, v2}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-virtual {v1, v0}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v1
    invoke-static {v1}, Lcom/anyandroid/samples/sound/PoolTest;->log(Ljava/lang/String;)V
    iget-object v0, p0, Lcom/anyandroid/samples/sound/PoolTest;->handler:Landroid/os/Handler;
    const-wide/16 v1, 0x1f4
    invoke-virtual {v0, p0, v1, v2}, Landroid/os/Handler;->postDelayed(Ljava/lang/Runnable;J)Z
    return-void
    :other
    invoke-virtual {p1}, Landroid/media/SoundPool;->release()V
    const-string v0, "fin du SoundPool"
    invoke-static {v0}, Lcom/anyandroid/samples/sound/PoolTest;->log(Ljava/lang/String;)V
    new-instance v0, Lcom/anyandroid/samples/sound/Mp3Test;
    invoke-direct {v0}, Lcom/anyandroid/samples/sound/Mp3Test;-><init>()V
    invoke-virtual {v0}, Lcom/anyandroid/samples/sound/Mp3Test;->run0()V
    return-void
.end method

.method public run()V
    .registers 4
    iget-object v0, p0, Lcom/anyandroid/samples/sound/PoolTest;->pool:Landroid/media/SoundPool;
    const-string v1, "/system/build.prop"
    const/4 v2, 0x1
    invoke-virtual {v0, v1, v2}, Landroid/media/SoundPool;->load(Ljava/lang/String;I)I
    return-void
.end method
