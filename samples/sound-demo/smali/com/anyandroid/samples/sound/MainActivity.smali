# Équivalent Java :
#
#   public class MainActivity extends Activity implements AudioTrack.OnPlaybackPositionUpdateListener {
#     AudioAttributes attrs;
#     AudioTrack stream;
#     AudioTrack tone;  // gardée jusqu'au marqueur : sans référence, le GC peut la collecter
#                       // et l'événement du marqueur (WeakReference) serait perdu
#
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       TextView t = new TextView(this);
#       t.setText("Son");
#       setContentView(t);
#       log("tampon minimal : " + AudioTrack.getMinBufferSize(22050, AudioFormat.CHANNEL_OUT_MONO,
#           AudioFormat.ENCODING_PCM_16BIT) + " octets");
#       // Un la de 441 Hz (50 échantillons par période), 0,25 s à 22050 Hz, en mode statique.
#       short[] tone = new short[5512];
#       for (int i = 0; i < tone.length; i++) tone[i] = (short) (8000 * Math.sin(2 * Math.PI * i / 50));
#       attrs = new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA)
#           .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build();
#       AudioFormat mono = new AudioFormat.Builder().setSampleRate(22050)
#           .setEncoding(AudioFormat.ENCODING_PCM_16BIT).setChannelMask(AudioFormat.CHANNEL_OUT_MONO).build();
#       AudioTrack track = tone = new AudioTrack(attrs, mono, 11024, AudioTrack.MODE_STATIC, 0);
#       log("statique : " + track.write(tone, 0, tone.length) + " échantillons écrits, état " + track.getState());
#       track.setNotificationMarkerPosition(5512);
#       track.setPlaybackPositionUpdateListener(this);
#       // Une seconde après : le marqueur vient après le premier plan (voir Play).
#       new Handler(Looper.getMainLooper()).postDelayed(new Play(track), 1000);
#     }
#
#     @Override public void onMarkerReached(AudioTrack track) {
#       log("marqueur atteint : tête à " + track.getPlaybackHeadPosition());
#       track.release();
#       // Un créneau de 1 kHz en stéréo flottant à 48 kHz, 0,2 s, en flux bloquant.
#       float[] square = new float[19200];
#       for (int i = 0; i < square.length; i++) square[i] = (i / 48) % 2 == 0 ? 0.25f : -0.25f;
#       AudioFormat stereo = new AudioFormat.Builder().setSampleRate(48000)
#           .setEncoding(AudioFormat.ENCODING_PCM_FLOAT).setChannelMask(AudioFormat.CHANNEL_OUT_STEREO).build();
#       stream = new AudioTrack(attrs, stereo, 76800, AudioTrack.MODE_STREAM, 0);
#       stream.play();
#       log("flux : " + stream.write(square, 0, square.length, AudioTrack.WRITE_BLOCKING) + " échantillons écrits");
#       stream.stop();  // joue ce qui reste
#       new Handler(Looper.getMainLooper()).post(new Poll(this));
#     }
#
#     @Override public void onPeriodicNotification(AudioTrack track) {}
#
#     // Appelé toutes les 50 ms jusqu'à ce que le flux ait tout joué.
#     boolean poll() {
#       int head = stream.getPlaybackHeadPosition();
#       if (head < 9600) return false;
#       log("flux joué : tête à " + head + ", état " + stream.getPlayState());
#       stream.release();
#       log("fin du son");
#       new MediaTest().run();  // puis MediaPlayer
#       return true;
#     }
#   }

.class public Lcom/anyandroid/samples/sound/MainActivity;
.super Landroid/app/Activity;
.implements Landroid/media/AudioTrack$OnPlaybackPositionUpdateListener;
.source "MainActivity.java"

.field static context:Landroid/content/Context;
.field attrs:Landroid/media/AudioAttributes;
.field stream:Landroid/media/AudioTrack;
.field tone:Landroid/media/AudioTrack;

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method static log(Ljava/lang/String;)V
    .registers 2
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v0, p0}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 14
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    sput-object p0, Lcom/anyandroid/samples/sound/MainActivity;->context:Landroid/content/Context;
    new-instance v0, Landroid/widget/TextView;
    invoke-direct {v0, p0}, Landroid/widget/TextView;-><init>(Landroid/content/Context;)V
    const-string v1, "Son"
    invoke-virtual {v0, v1}, Landroid/widget/TextView;->setText(Ljava/lang/CharSequence;)V
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/sound/MainActivity;->setContentView(Landroid/view/View;)V

    # tampon minimal
    const/16 v0, 0x5622
    const/4 v1, 0x4
    const/4 v2, 0x2
    invoke-static {v0, v1, v2}, Landroid/media/AudioTrack;->getMinBufferSize(III)I
    move-result v0
    new-instance v1, Ljava/lang/StringBuilder;
    const-string v2, "tampon minimal : "
    invoke-direct {v1, v2}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-virtual {v1, v0}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v2, " octets"
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v1
    invoke-static {v1}, Lcom/anyandroid/samples/sound/MainActivity;->log(Ljava/lang/String;)V

    # short[] tone = sin(2 pi i / 50) * 8000
    const/16 v0, 0x1588
    new-array v1, v0, [S
    const/4 v2, 0x0
    :fill
    if-ge v2, v0, :filled
    int-to-double v3, v2
    const-wide v5, 0x401921fb54442d18L    # 2 pi
    mul-double/2addr v3, v5
    const-wide/high16 v5, 0x4049000000000000L    # 50.0
    div-double/2addr v3, v5
    invoke-static {v3, v4}, Ljava/lang/Math;->sin(D)D
    move-result-wide v3
    const-wide v5, 0x40bf400000000000L    # 8000.0
    mul-double/2addr v3, v5
    double-to-int v3, v3
    int-to-short v3, v3
    aput-short v3, v1, v2
    add-int/lit8 v2, v2, 0x1
    goto :fill
    :filled

    # attributs
    new-instance v2, Landroid/media/AudioAttributes$Builder;
    invoke-direct {v2}, Landroid/media/AudioAttributes$Builder;-><init>()V
    const/4 v3, 0x1
    invoke-virtual {v2, v3}, Landroid/media/AudioAttributes$Builder;->setUsage(I)Landroid/media/AudioAttributes$Builder;
    move-result-object v2
    const/4 v3, 0x2
    invoke-virtual {v2, v3}, Landroid/media/AudioAttributes$Builder;->setContentType(I)Landroid/media/AudioAttributes$Builder;
    move-result-object v2
    invoke-virtual {v2}, Landroid/media/AudioAttributes$Builder;->build()Landroid/media/AudioAttributes;
    move-result-object v2
    iput-object v2, p0, Lcom/anyandroid/samples/sound/MainActivity;->attrs:Landroid/media/AudioAttributes;

    # format mono 22050 16 bits
    new-instance v3, Landroid/media/AudioFormat$Builder;
    invoke-direct {v3}, Landroid/media/AudioFormat$Builder;-><init>()V
    const/16 v4, 0x5622
    invoke-virtual {v3, v4}, Landroid/media/AudioFormat$Builder;->setSampleRate(I)Landroid/media/AudioFormat$Builder;
    move-result-object v3
    const/4 v4, 0x2
    invoke-virtual {v3, v4}, Landroid/media/AudioFormat$Builder;->setEncoding(I)Landroid/media/AudioFormat$Builder;
    move-result-object v3
    const/4 v4, 0x4
    invoke-virtual {v3, v4}, Landroid/media/AudioFormat$Builder;->setChannelMask(I)Landroid/media/AudioFormat$Builder;
    move-result-object v3
    invoke-virtual {v3}, Landroid/media/AudioFormat$Builder;->build()Landroid/media/AudioFormat;
    move-result-object v3

    # new AudioTrack(attrs, mono, 11024, MODE_STATIC, 0)
    new-instance v4, Landroid/media/AudioTrack;
    move-object v5, v2
    move-object v6, v3
    const/16 v7, 0x2b10
    const/4 v8, 0x0
    const/4 v9, 0x0
    invoke-direct/range {v4 .. v9}, Landroid/media/AudioTrack;-><init>(Landroid/media/AudioAttributes;Landroid/media/AudioFormat;III)V
    iput-object v4, p0, Lcom/anyandroid/samples/sound/MainActivity;->tone:Landroid/media/AudioTrack;
    const/4 v5, 0x0
    invoke-virtual {v4, v1, v5, v0}, Landroid/media/AudioTrack;->write([SII)I
    move-result v5
    new-instance v6, Ljava/lang/StringBuilder;
    const-string v7, "statique : "
    invoke-direct {v6, v7}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-virtual {v6, v5}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v7, " \u00e9chantillons \u00e9crits, \u00e9tat "
    invoke-virtual {v6, v7}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v4}, Landroid/media/AudioTrack;->getState()I
    move-result v7
    invoke-virtual {v6, v7}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    invoke-virtual {v6}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v6
    invoke-static {v6}, Lcom/anyandroid/samples/sound/MainActivity;->log(Ljava/lang/String;)V
    invoke-virtual {v4, v0}, Landroid/media/AudioTrack;->setNotificationMarkerPosition(I)I
    invoke-virtual {v4, p0}, Landroid/media/AudioTrack;->setPlaybackPositionUpdateListener(Landroid/media/AudioTrack$OnPlaybackPositionUpdateListener;)V
    new-instance v0, Landroid/os/Handler;
    invoke-static {}, Landroid/os/Looper;->getMainLooper()Landroid/os/Looper;
    move-result-object v1
    invoke-direct {v0, v1}, Landroid/os/Handler;-><init>(Landroid/os/Looper;)V
    new-instance v1, Lcom/anyandroid/samples/sound/Play;
    invoke-direct {v1, v4}, Lcom/anyandroid/samples/sound/Play;-><init>(Landroid/media/AudioTrack;)V
    const-wide/16 v2, 0x3e8
    invoke-virtual {v0, v1, v2, v3}, Landroid/os/Handler;->postDelayed(Ljava/lang/Runnable;J)Z
    return-void
.end method

.method public onMarkerReached(Landroid/media/AudioTrack;)V
    .registers 14
    new-instance v0, Ljava/lang/StringBuilder;
    const-string v1, "marqueur atteint : t\u00eate \u00e0 "
    invoke-direct {v0, v1}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-virtual {p1}, Landroid/media/AudioTrack;->getPlaybackHeadPosition()I
    move-result v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-static {v0}, Lcom/anyandroid/samples/sound/MainActivity;->log(Ljava/lang/String;)V
    invoke-virtual {p1}, Landroid/media/AudioTrack;->release()V

    # float[] square: +-0.25, 48 samples (24 stereo frames) per half period
    const/16 v0, 0x4b00
    new-array v1, v0, [F
    const/4 v2, 0x0
    :fill
    if-ge v2, v0, :filled
    div-int/lit8 v3, v2, 0x30
    rem-int/lit8 v3, v3, 0x2
    if-nez v3, :neg
    const/high16 v4, 0x3e800000    # 0.25
    goto :put
    :neg
    const/high16 v4, -0x41800000    # -0.25
    :put
    aput v4, v1, v2
    add-int/lit8 v2, v2, 0x1
    goto :fill
    :filled

    new-instance v3, Landroid/media/AudioFormat$Builder;
    invoke-direct {v3}, Landroid/media/AudioFormat$Builder;-><init>()V
    const v4, 0xbb80
    invoke-virtual {v3, v4}, Landroid/media/AudioFormat$Builder;->setSampleRate(I)Landroid/media/AudioFormat$Builder;
    move-result-object v3
    const/4 v4, 0x4
    invoke-virtual {v3, v4}, Landroid/media/AudioFormat$Builder;->setEncoding(I)Landroid/media/AudioFormat$Builder;
    move-result-object v3
    const/16 v4, 0xc
    invoke-virtual {v3, v4}, Landroid/media/AudioFormat$Builder;->setChannelMask(I)Landroid/media/AudioFormat$Builder;
    move-result-object v3
    invoke-virtual {v3}, Landroid/media/AudioFormat$Builder;->build()Landroid/media/AudioFormat;
    move-result-object v3

    new-instance v4, Landroid/media/AudioTrack;
    iget-object v5, p0, Lcom/anyandroid/samples/sound/MainActivity;->attrs:Landroid/media/AudioAttributes;
    move-object v6, v3
    const v7, 0x12c00
    const/4 v8, 0x1
    const/4 v9, 0x0
    invoke-direct/range {v4 .. v9}, Landroid/media/AudioTrack;-><init>(Landroid/media/AudioAttributes;Landroid/media/AudioFormat;III)V
    iput-object v4, p0, Lcom/anyandroid/samples/sound/MainActivity;->stream:Landroid/media/AudioTrack;
    invoke-virtual {v4}, Landroid/media/AudioTrack;->play()V
    const/4 v5, 0x0
    const/4 v6, 0x0
    invoke-virtual {v4, v1, v5, v0, v6}, Landroid/media/AudioTrack;->write([FIII)I
    move-result v5
    new-instance v6, Ljava/lang/StringBuilder;
    const-string v7, "flux : "
    invoke-direct {v6, v7}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-virtual {v6, v5}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v7, " \u00e9chantillons \u00e9crits"
    invoke-virtual {v6, v7}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v6}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v6
    invoke-static {v6}, Lcom/anyandroid/samples/sound/MainActivity;->log(Ljava/lang/String;)V
    invoke-virtual {v4}, Landroid/media/AudioTrack;->stop()V
    new-instance v5, Landroid/os/Handler;
    invoke-static {}, Landroid/os/Looper;->getMainLooper()Landroid/os/Looper;
    move-result-object v6
    invoke-direct {v5, v6}, Landroid/os/Handler;-><init>(Landroid/os/Looper;)V
    new-instance v6, Lcom/anyandroid/samples/sound/Poll;
    invoke-direct {v6, p0, v5}, Lcom/anyandroid/samples/sound/Poll;-><init>(Lcom/anyandroid/samples/sound/MainActivity;Landroid/os/Handler;)V
    invoke-virtual {v5, v6}, Landroid/os/Handler;->post(Ljava/lang/Runnable;)Z
    return-void
.end method

.method public onPeriodicNotification(Landroid/media/AudioTrack;)V
    .registers 2
    return-void
.end method

.method poll()Z
    .registers 5
    iget-object v0, p0, Lcom/anyandroid/samples/sound/MainActivity;->stream:Landroid/media/AudioTrack;
    invoke-virtual {v0}, Landroid/media/AudioTrack;->getPlaybackHeadPosition()I
    move-result v1
    const/16 v2, 0x2580
    if-ge v1, v2, :done
    const/4 v1, 0x0
    return v1
    :done
    new-instance v2, Ljava/lang/StringBuilder;
    const-string v3, "flux jou\u00e9 : t\u00eate \u00e0 "
    invoke-direct {v2, v3}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-virtual {v2, v1}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v3, ", \u00e9tat "
    invoke-virtual {v2, v3}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Landroid/media/AudioTrack;->getPlayState()I
    move-result v3
    invoke-virtual {v2, v3}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    invoke-virtual {v2}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v2
    invoke-static {v2}, Lcom/anyandroid/samples/sound/MainActivity;->log(Ljava/lang/String;)V
    invoke-virtual {v0}, Landroid/media/AudioTrack;->release()V
    const-string v2, "fin du son"
    invoke-static {v2}, Lcom/anyandroid/samples/sound/MainActivity;->log(Ljava/lang/String;)V
    new-instance v2, Lcom/anyandroid/samples/sound/MediaTest;
    invoke-direct {v2}, Lcom/anyandroid/samples/sound/MediaTest;-><init>()V
    invoke-virtual {v2}, Lcom/anyandroid/samples/sound/MediaTest;->run()V
    const/4 v1, 0x1
    return v1
.end method
