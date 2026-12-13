# Le départ de la piste statique, une seconde après onCreate : son marqueur (0,25 s de lecture)
# vient ainsi toujours après le passage de l'activité au premier plan, quelle que soit la durée
# du démarrage (sans ce délai, l'ordre des lignes dépendait de la charge de la machine).
#
#   final class Play implements Runnable {
#     final AudioTrack track;
#     Play(AudioTrack track) { this.track = track; }
#     @Override public void run() { track.play(); }
#   }

.class final Lcom/anyandroid/samples/sound/Play;
.super Ljava/lang/Object;
.implements Ljava/lang/Runnable;
.source "MainActivity.java"

.field private final track:Landroid/media/AudioTrack;

.method constructor <init>(Landroid/media/AudioTrack;)V
    .registers 2
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    iput-object p1, p0, Lcom/anyandroid/samples/sound/Play;->track:Landroid/media/AudioTrack;
    return-void
.end method

.method public run()V
    .registers 2
    iget-object v0, p0, Lcom/anyandroid/samples/sound/Play;->track:Landroid/media/AudioTrack;
    invoke-virtual {v0}, Landroid/media/AudioTrack;->play()V
    return-void
.end method
