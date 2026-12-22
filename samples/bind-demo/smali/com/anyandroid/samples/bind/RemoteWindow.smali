# Équivalent Java :
#
#   // Dans le processus « :remote » : une fenêtre ajoutée au gestionnaire de fenêtres, que le
#   // premier processus compose à l'écran (couches et tampons d'un autre processus).
#   final class RemoteWindow implements Runnable, View.OnClickListener {
#     final Context context;
#     RemoteWindow(Context context) { this.context = context; }
#     @Override public void run() {
#       TextView view = new TextView(context);
#       view.setText("fenêtre de :remote");
#       view.setBackgroundColor(0xFF2E7D32);
#       view.setOnClickListener(this);  // un appui vient du répartiteur du premier processus (M2b)
#       WindowManager.LayoutParams lp = new WindowManager.LayoutParams(800, 400,
#           WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY,
#           WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE, PixelFormat.TRANSLUCENT);
#       lp.gravity = Gravity.CENTER;
#       context.getSystemService(WindowManager.class).addView(view, lp);
#       System.err.println("distant : fenêtre ajoutée par " + Application.getProcessName());  // pas dans la référence : en concurrence avec les fils de liaison
#     }
#     @Override public void onClick(View v) {
#       v.setBackgroundColor(0xFF1565C0);
#       System.out.println("distant : appui reçu par " + Application.getProcessName());
#     }
#   }
.class final Lcom/anyandroid/samples/bind/RemoteWindow;
.super Ljava/lang/Object;
.implements Ljava/lang/Runnable;
.implements Landroid/view/View$OnClickListener;
.source "RemoteWindow.java"

.field final context:Landroid/content/Context;

.method constructor <init>(Landroid/content/Context;)V
    .registers 2
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    iput-object p1, p0, Lcom/anyandroid/samples/bind/RemoteWindow;->context:Landroid/content/Context;
    return-void
.end method

.method public run()V
    .registers 9
    iget-object v0, p0, Lcom/anyandroid/samples/bind/RemoteWindow;->context:Landroid/content/Context;
    new-instance v1, Landroid/widget/TextView;
    invoke-direct {v1, v0}, Landroid/widget/TextView;-><init>(Landroid/content/Context;)V
    const-string v2, "fenêtre de :remote"
    invoke-virtual {v1, v2}, Landroid/widget/TextView;->setText(Ljava/lang/CharSequence;)V
    const v2, -0xd182ce
    invoke-virtual {v1, v2}, Landroid/view/View;->setBackgroundColor(I)V
    invoke-virtual {v1, p0}, Landroid/view/View;->setOnClickListener(Landroid/view/View$OnClickListener;)V
    new-instance v2, Landroid/view/WindowManager$LayoutParams;
    const/16 v3, 0x320
    const/16 v4, 0x190
    const/16 v5, 0x7f6
    const/16 v6, 0x8
    const/4 v7, -0x3
    invoke-direct/range {v2 .. v7}, Landroid/view/WindowManager$LayoutParams;-><init>(IIIII)V
    const/16 v3, 0x11
    iput v3, v2, Landroid/view/WindowManager$LayoutParams;->gravity:I
    const-class v3, Landroid/view/WindowManager;
    invoke-virtual {v0, v3}, Landroid/content/Context;->getSystemService(Ljava/lang/Class;)Ljava/lang/Object;
    move-result-object v3
    check-cast v3, Landroid/view/WindowManager;
    invoke-interface {v3, v1, v2}, Landroid/view/WindowManager;->addView(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V
    new-instance v1, Ljava/lang/StringBuilder;
    invoke-direct {v1}, Ljava/lang/StringBuilder;-><init>()V
    const-string v2, "distant : fenêtre ajoutée par "
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-static {}, Landroid/app/Application;->getProcessName()Ljava/lang/String;
    move-result-object v2
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v1
    sget-object v2, Ljava/lang/System;->err:Ljava/io/PrintStream;
    invoke-virtual {v2, v1}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method

.method public onClick(Landroid/view/View;)V
    .registers 4
    const v0, -0xea9a40
    invoke-virtual {p1, v0}, Landroid/view/View;->setBackgroundColor(I)V
    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    const-string v1, "distant : appui reçu par "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-static {}, Landroid/app/Application;->getProcessName()Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    sget-object v1, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v1, v0}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method
