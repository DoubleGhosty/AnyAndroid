# Équivalent Java :
#
#   public class MainActivity extends Activity implements SurfaceHolder.Callback {
#     static { System.loadLibrary("glnative"); }
#     private static native void start(Surface surface, boolean gl);  // un fil natif y dessine
#     private static native void stop(boolean gl);                    // et se termine
#     private SurfaceHolder glHolder;                                 // la vue du haut
#
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       LinearLayout column = new LinearLayout(this);
#       column.setOrientation(LinearLayout.VERTICAL);
#       glHolder = add(column);
#       add(column);
#       setContentView(column);
#     }
#     private SurfaceHolder add(LinearLayout column) {
#       SurfaceView view = new SurfaceView(this);
#       view.getHolder().addCallback(this);
#       column.addView(view, new LinearLayout.LayoutParams(-1, 0, 1f));
#       return view.getHolder();
#     }
#     public void surfaceCreated(SurfaceHolder h) { start(h.getSurface(), h == glHolder); }
#     public void surfaceChanged(SurfaceHolder h, int format, int width, int height) {}
#     public void surfaceDestroyed(SurfaceHolder h) { stop(h == glHolder); }
#   }

.class public Lcom/anyandroid/samples/glnative/MainActivity;
.super Landroid/app/Activity;
.source "MainActivity.java"
.implements Landroid/view/SurfaceHolder$Callback;

.field private glHolder:Landroid/view/SurfaceHolder;

.method static constructor <clinit>()V
    .registers 1
    const-string v0, "glnative"
    invoke-static {v0}, Ljava/lang/System;->loadLibrary(Ljava/lang/String;)V
    return-void
.end method

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method private static native start(Landroid/view/Surface;Z)V
.end method

.method private static native stop(Z)V
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 5
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    new-instance v0, Landroid/widget/LinearLayout;
    invoke-direct {v0, p0}, Landroid/widget/LinearLayout;-><init>(Landroid/content/Context;)V
    const/4 v1, 0x1
    invoke-virtual {v0, v1}, Landroid/widget/LinearLayout;->setOrientation(I)V
    invoke-direct {p0, v0}, Lcom/anyandroid/samples/glnative/MainActivity;->add(Landroid/widget/LinearLayout;)Landroid/view/SurfaceHolder;
    move-result-object v1
    iput-object v1, p0, Lcom/anyandroid/samples/glnative/MainActivity;->glHolder:Landroid/view/SurfaceHolder;
    invoke-direct {p0, v0}, Lcom/anyandroid/samples/glnative/MainActivity;->add(Landroid/widget/LinearLayout;)Landroid/view/SurfaceHolder;
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/glnative/MainActivity;->setContentView(Landroid/view/View;)V
    return-void
.end method

.method private add(Landroid/widget/LinearLayout;)Landroid/view/SurfaceHolder;
    .registers 8
    new-instance v0, Landroid/view/SurfaceView;
    invoke-direct {v0, p0}, Landroid/view/SurfaceView;-><init>(Landroid/content/Context;)V
    invoke-virtual {v0}, Landroid/view/SurfaceView;->getHolder()Landroid/view/SurfaceHolder;
    move-result-object v1
    invoke-interface {v1, p0}, Landroid/view/SurfaceHolder;->addCallback(Landroid/view/SurfaceHolder$Callback;)V
    new-instance v2, Landroid/widget/LinearLayout$LayoutParams;
    const/4 v3, -0x1
    const/4 v4, 0x0
    const/high16 v5, 0x3f800000
    invoke-direct {v2, v3, v4, v5}, Landroid/widget/LinearLayout$LayoutParams;-><init>(IIF)V
    invoke-virtual {p1, v0, v2}, Landroid/widget/LinearLayout;->addView(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V
    return-object v1
.end method

.method public surfaceCreated(Landroid/view/SurfaceHolder;)V
    .registers 4
    invoke-direct {p0, p1}, Lcom/anyandroid/samples/glnative/MainActivity;->isGl(Landroid/view/SurfaceHolder;)Z
    move-result v0
    invoke-interface {p1}, Landroid/view/SurfaceHolder;->getSurface()Landroid/view/Surface;
    move-result-object v1
    invoke-static {v1, v0}, Lcom/anyandroid/samples/glnative/MainActivity;->start(Landroid/view/Surface;Z)V
    return-void
.end method

.method public surfaceChanged(Landroid/view/SurfaceHolder;III)V
    .registers 5
    return-void
.end method

.method public surfaceDestroyed(Landroid/view/SurfaceHolder;)V
    .registers 3
    invoke-direct {p0, p1}, Lcom/anyandroid/samples/glnative/MainActivity;->isGl(Landroid/view/SurfaceHolder;)Z
    move-result v0
    invoke-static {v0}, Lcom/anyandroid/samples/glnative/MainActivity;->stop(Z)V
    return-void
.end method

.method private isGl(Landroid/view/SurfaceHolder;)Z
    .registers 3
    iget-object v0, p0, Lcom/anyandroid/samples/glnative/MainActivity;->glHolder:Landroid/view/SurfaceHolder;
    if-ne v0, p1, :other
    const/4 v0, 0x1
    return v0
    :other
    const/4 v0, 0x0
    return v0
.end method
