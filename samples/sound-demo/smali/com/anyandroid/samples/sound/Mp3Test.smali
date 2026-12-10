# Équivalent Java : un MP3 des assets de l'APK (stocké sans compression), préparé en synchrone.
#
#   final class Mp3Test implements MediaPlayer.OnCompletionListener {
#     void run0() throws IOException {
#       AssetFileDescriptor afd = MainActivity.context.getAssets().openFd("tone.mp3");
#       MediaPlayer mp = new MediaPlayer();
#       mp.setDataSource(afd.getFileDescriptor(), afd.getStartOffset(), afd.getLength());
#       afd.close();
#       mp.prepare();
#       log("mp3 : " + mp.getDuration() + " ms");
#       mp.setOnCompletionListener(this);
#       mp.start();
#     }
#
#     @Override public void onCompletion(MediaPlayer mp) {
#       log("mp3 joué jusqu'à " + mp.getCurrentPosition() + " ms");
#       mp.release();
#       log("fin du mp3");
#     }
#   }

.class final Lcom/anyandroid/samples/sound/Mp3Test;
.super Ljava/lang/Object;
.implements Landroid/media/MediaPlayer$OnCompletionListener;
.source "Mp3Test.java"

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

.method run0()V
    .registers 10
    sget-object v0, Lcom/anyandroid/samples/sound/MainActivity;->context:Landroid/content/Context;
    invoke-virtual {v0}, Landroid/content/Context;->getAssets()Landroid/content/res/AssetManager;
    move-result-object v0
    const-string v1, "tone.mp3"
    invoke-virtual {v0, v1}, Landroid/content/res/AssetManager;->openFd(Ljava/lang/String;)Landroid/content/res/AssetFileDescriptor;
    move-result-object v0
    new-instance v1, Landroid/media/MediaPlayer;
    invoke-direct {v1}, Landroid/media/MediaPlayer;-><init>()V
    invoke-virtual {v0}, Landroid/content/res/AssetFileDescriptor;->getFileDescriptor()Ljava/io/FileDescriptor;
    move-result-object v3
    invoke-virtual {v0}, Landroid/content/res/AssetFileDescriptor;->getStartOffset()J
    move-result-wide v4
    invoke-virtual {v0}, Landroid/content/res/AssetFileDescriptor;->getLength()J
    move-result-wide v6
    move-object v2, v1
    invoke-virtual/range {v2 .. v7}, Landroid/media/MediaPlayer;->setDataSource(Ljava/io/FileDescriptor;JJ)V
    invoke-virtual {v0}, Landroid/content/res/AssetFileDescriptor;->close()V
    invoke-virtual {v1}, Landroid/media/MediaPlayer;->prepare()V
    new-instance v2, Ljava/lang/StringBuilder;
    const-string v3, "mp3 : "
    invoke-direct {v2, v3}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-virtual {v1}, Landroid/media/MediaPlayer;->getDuration()I
    move-result v3
    invoke-virtual {v2, v3}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v3, " ms"
    invoke-virtual {v2, v3}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v2}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v2
    invoke-static {v2}, Lcom/anyandroid/samples/sound/Mp3Test;->log(Ljava/lang/String;)V
    invoke-virtual {v1, p0}, Landroid/media/MediaPlayer;->setOnCompletionListener(Landroid/media/MediaPlayer$OnCompletionListener;)V
    invoke-virtual {v1}, Landroid/media/MediaPlayer;->start()V
    return-void
.end method

.method public onCompletion(Landroid/media/MediaPlayer;)V
    .registers 5
    new-instance v0, Ljava/lang/StringBuilder;
    const-string v1, "mp3 jou\u00e9 jusqu\u0027\u00e0 "
    invoke-direct {v0, v1}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-virtual {p1}, Landroid/media/MediaPlayer;->getCurrentPosition()I
    move-result v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v1, " ms"
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-static {v0}, Lcom/anyandroid/samples/sound/Mp3Test;->log(Ljava/lang/String;)V
    invoke-virtual {p1}, Landroid/media/MediaPlayer;->release()V
    const-string v0, "fin du mp3"
    invoke-static {v0}, Lcom/anyandroid/samples/sound/Mp3Test;->log(Ljava/lang/String;)V
    return-void
.end method
