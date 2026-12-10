# Équivalent Java :
#
#   final class Util {
#     // « paysage 731x411 dp, rotation 1 » : la configuration et la rotation de l'écran.
#     static String describe(Activity a, Configuration c) {
#       return (c.orientation == Configuration.ORIENTATION_LANDSCAPE ? "paysage " : "portrait ")
#           + c.screenWidthDp + "x" + c.screenHeightDp + " dp, rotation " + a.getDisplay().getRotation();
#     }
#
#     static void log(String s) { System.out.println(s); }
#
#     // Un texte plein écran ; le toucher ouvre `next` (null : rien).
#     static void show(final Activity a, String label, final Class<?> next) {
#       TextView t = new TextView(a);
#       t.setText(label);
#       t.setTextSize(28);
#       if (next != null) t.setOnClickListener(v -> a.startActivity(new Intent(a, next)));
#       a.setContentView(t);
#     }
#   }

.class final Lcom/anyandroid/samples/rotation/Util;
.super Ljava/lang/Object;
.source "Util.java"

.method static describe(Landroid/app/Activity;Landroid/content/res/Configuration;)Ljava/lang/String;
    .registers 6
    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    iget v1, p1, Landroid/content/res/Configuration;->orientation:I
    const/4 v2, 0x2
    if-ne v1, v2, :portrait
    const-string v1, "paysage "
    goto :append
    :portrait
    const-string v1, "portrait "
    :append
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    iget v1, p1, Landroid/content/res/Configuration;->screenWidthDp:I
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v1, "x"
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    iget v1, p1, Landroid/content/res/Configuration;->screenHeightDp:I
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v1, " dp, rotation "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {p0}, Landroid/app/Activity;->getDisplay()Landroid/view/Display;
    move-result-object v1
    invoke-virtual {v1}, Landroid/view/Display;->getRotation()I
    move-result v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    return-object v0
.end method

.method static log(Ljava/lang/String;)V
    .registers 2
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v0, p0}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method

.method static show(Landroid/app/Activity;Ljava/lang/String;Ljava/lang/Class;)V
    .registers 6
    new-instance v0, Landroid/widget/TextView;
    invoke-direct {v0, p0}, Landroid/widget/TextView;-><init>(Landroid/content/Context;)V
    invoke-virtual {v0, p1}, Landroid/widget/TextView;->setText(Ljava/lang/CharSequence;)V
    const/high16 v1, 0x41e00000
    invoke-virtual {v0, v1}, Landroid/widget/TextView;->setTextSize(F)V
    if-eqz p2, :set
    new-instance v1, Lcom/anyandroid/samples/rotation/Util$Open;
    invoke-direct {v1, p0, p2}, Lcom/anyandroid/samples/rotation/Util$Open;-><init>(Landroid/app/Activity;Ljava/lang/Class;)V
    invoke-virtual {v0, v1}, Landroid/widget/TextView;->setOnClickListener(Landroid/view/View$OnClickListener;)V
    :set
    invoke-virtual {p0, v0}, Landroid/app/Activity;->setContentView(Landroid/view/View;)V
    return-void
.end method
