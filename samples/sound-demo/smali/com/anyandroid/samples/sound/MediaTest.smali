# Équivalent Java : MediaPlayer sur de vrais fichiers de l'image système.
#
#   final class MediaTest implements MediaPlayer.OnPreparedListener, MediaPlayer.OnSeekCompleteListener,
#       MediaPlayer.OnCompletionListener, MediaPlayer.OnErrorListener {
#     MediaPlayer player;
#
#     // Une alarme Ogg Vorbis du système, préparée de façon asynchrone.
#     void run() throws IOException {
#       player = new MediaPlayer();
#       player.setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_ALARM).build());
#       player.setDataSource("/system/product/media/audio/alarms/Alarm_Beep_02.ogg");
#       player.setOnPreparedListener(this);
#       player.setOnSeekCompleteListener(this);
#       player.setOnCompletionListener(this);
#       player.setOnErrorListener(this);
#       player.prepareAsync();
#     }
#
#     @Override public void onPrepared(MediaPlayer mp) {
#       log("préparé : " + mp.getDuration() + " ms, en lecture " + mp.isPlaying());
#       mp.seekTo(100);
#     }
#
#     @Override public void onSeekComplete(MediaPlayer mp) {
#       log("déplacé à " + mp.getCurrentPosition() + " ms");
#       mp.start();
#       log("en lecture " + mp.isPlaying());
#     }
#
#     @Override public void onCompletion(MediaPlayer mp) {
#       log("lecture terminée à " + mp.getCurrentPosition() + " ms");
#       mp.release();
#       // Un fichier qui n'est pas du son : l'erreur arrive à la préparation.
#       MediaPlayer bad = new MediaPlayer();
#       bad.setOnErrorListener(this);
#       bad.setDataSource("/system/build.prop");
#       bad.prepareAsync();
#     }
#
#     @Override public boolean onError(MediaPlayer mp, int what, int extra) {
#       log("erreur : " + what + ", " + extra);
#       mp.release();
#       log("fin du lecteur");
#       new PoolTest().run0();  // puis SoundPool
#       return true;
#     }
#   }

.class final Lcom/anyandroid/samples/sound/MediaTest;
.super Ljava/lang/Object;
.implements Landroid/media/MediaPlayer$OnPreparedListener;
.implements Landroid/media/MediaPlayer$OnSeekCompleteListener;
.implements Landroid/media/MediaPlayer$OnCompletionListener;
.implements Landroid/media/MediaPlayer$OnErrorListener;
.source "MediaTest.java"

.method constructor <init>()V
    .registers 1
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    return-void
.end method

.method static log(Ljava/lang/String;)V
    .registers 2
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v0, p0}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method

.method run()V
    .registers 4
    new-instance v0, Landroid/media/MediaPlayer;
    invoke-direct {v0}, Landroid/media/MediaPlayer;-><init>()V
    new-instance v1, Landroid/media/AudioAttributes$Builder;
    invoke-direct {v1}, Landroid/media/AudioAttributes$Builder;-><init>()V
    const/4 v2, 0x4
    invoke-virtual {v1, v2}, Landroid/media/AudioAttributes$Builder;->setUsage(I)Landroid/media/AudioAttributes$Builder;
    move-result-object v1
    invoke-virtual {v1}, Landroid/media/AudioAttributes$Builder;->build()Landroid/media/AudioAttributes;
    move-result-object v1
    invoke-virtual {v0, v1}, Landroid/media/MediaPlayer;->setAudioAttributes(Landroid/media/AudioAttributes;)V
    const-string v1, "/system/product/media/audio/alarms/Alarm_Beep_02.ogg"
    invoke-virtual {v0, v1}, Landroid/media/MediaPlayer;->setDataSource(Ljava/lang/String;)V
    invoke-virtual {v0, p0}, Landroid/media/MediaPlayer;->setOnPreparedListener(Landroid/media/MediaPlayer$OnPreparedListener;)V
    invoke-virtual {v0, p0}, Landroid/media/MediaPlayer;->setOnSeekCompleteListener(Landroid/media/MediaPlayer$OnSeekCompleteListener;)V
    invoke-virtual {v0, p0}, Landroid/media/MediaPlayer;->setOnCompletionListener(Landroid/media/MediaPlayer$OnCompletionListener;)V
    invoke-virtual {v0, p0}, Landroid/media/MediaPlayer;->setOnErrorListener(Landroid/media/MediaPlayer$OnErrorListener;)V
    invoke-virtual {v0}, Landroid/media/MediaPlayer;->prepareAsync()V
    return-void
.end method

.method public onPrepared(Landroid/media/MediaPlayer;)V
    .registers 5
    new-instance v0, Ljava/lang/StringBuilder;
    const-string v1, "pr\u00e9par\u00e9 : "
    invoke-direct {v0, v1}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-virtual {p1}, Landroid/media/MediaPlayer;->getDuration()I
    move-result v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v1, " ms, en lecture "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {p1}, Landroid/media/MediaPlayer;->isPlaying()Z
    move-result v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Z)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-static {v0}, Lcom/anyandroid/samples/sound/MediaTest;->log(Ljava/lang/String;)V
    const/16 v0, 0x64
    invoke-virtual {p1, v0}, Landroid/media/MediaPlayer;->seekTo(I)V
    return-void
.end method

.method public onSeekComplete(Landroid/media/MediaPlayer;)V
    .registers 5
    new-instance v0, Ljava/lang/StringBuilder;
    const-string v1, "d\u00e9plac\u00e9 \u00e0 "
    invoke-direct {v0, v1}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-virtual {p1}, Landroid/media/MediaPlayer;->getCurrentPosition()I
    move-result v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v1, " ms"
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-static {v0}, Lcom/anyandroid/samples/sound/MediaTest;->log(Ljava/lang/String;)V
    invoke-virtual {p1}, Landroid/media/MediaPlayer;->start()V
    new-instance v0, Ljava/lang/StringBuilder;
    const-string v1, "en lecture "
    invoke-direct {v0, v1}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-virtual {p1}, Landroid/media/MediaPlayer;->isPlaying()Z
    move-result v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Z)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-static {v0}, Lcom/anyandroid/samples/sound/MediaTest;->log(Ljava/lang/String;)V
    return-void
.end method

.method public onCompletion(Landroid/media/MediaPlayer;)V
    .registers 5
    new-instance v0, Ljava/lang/StringBuilder;
    const-string v1, "lecture termin\u00e9e \u00e0 "
    invoke-direct {v0, v1}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-virtual {p1}, Landroid/media/MediaPlayer;->getCurrentPosition()I
    move-result v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v1, " ms"
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-static {v0}, Lcom/anyandroid/samples/sound/MediaTest;->log(Ljava/lang/String;)V
    invoke-virtual {p1}, Landroid/media/MediaPlayer;->release()V
    new-instance v0, Landroid/media/MediaPlayer;
    invoke-direct {v0}, Landroid/media/MediaPlayer;-><init>()V
    invoke-virtual {v0, p0}, Landroid/media/MediaPlayer;->setOnErrorListener(Landroid/media/MediaPlayer$OnErrorListener;)V
    const-string v1, "/system/build.prop"
    invoke-virtual {v0, v1}, Landroid/media/MediaPlayer;->setDataSource(Ljava/lang/String;)V
    invoke-virtual {v0}, Landroid/media/MediaPlayer;->prepareAsync()V
    return-void
.end method

.method public onError(Landroid/media/MediaPlayer;II)Z
    .registers 7
    new-instance v0, Ljava/lang/StringBuilder;
    const-string v1, "erreur : "
    invoke-direct {v0, v1}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-virtual {v0, p2}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v1, ", "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0, p3}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-static {v0}, Lcom/anyandroid/samples/sound/MediaTest;->log(Ljava/lang/String;)V
    invoke-virtual {p1}, Landroid/media/MediaPlayer;->release()V
    const-string v0, "fin du lecteur"
    invoke-static {v0}, Lcom/anyandroid/samples/sound/MediaTest;->log(Ljava/lang/String;)V
    new-instance v0, Lcom/anyandroid/samples/sound/PoolTest;
    invoke-direct {v0}, Lcom/anyandroid/samples/sound/PoolTest;-><init>()V
    invoke-virtual {v0}, Lcom/anyandroid/samples/sound/PoolTest;->run0()V
    const/4 v0, 0x1
    return v0
.end method
