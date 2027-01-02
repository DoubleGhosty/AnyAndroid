# Équivalent Java :
#
#   public class MainActivity extends Activity implements SurfaceHolder.Callback2, Consumer<SyncFence> {
#     static { System.loadLibrary("nativesurface"); }
#     private static native void draw(Surface window);                                  // ASurfaceControl
#     private static native void fill(HardwareBuffer buffer);                           // four colors
#     private static native void change(SurfaceControl control, SurfaceControl.Transaction transaction);
#     private boolean drawn;
#
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       getWindow().takeSurface(this);
#     }
#     private static HardwareBuffer picture() {
#       HardwareBuffer b = HardwareBuffer.create(64, 32, HardwareBuffer.RGBA_8888, 1, 0x933);  // CPU, sampled, composer
#       fill(b);
#       return b;
#     }
#     @Override public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
#       if (drawn) return;
#       drawn = true;
#       draw(holder.getSurface());
#       SurfaceControl control = new SurfaceControl.Builder().setName("java").build();
#       SurfaceControl.Transaction t = getWindow().getRootSurfaceControl().buildReparentTransaction(control);
#       t.setBuffer(control, picture(), null, this);
#       t.setCrop(control, new Rect(0, 0, 64, 16)).setPosition(control, 600, 1400).setScale(control, 5, 5);
#       t.setVisibility(control, true);
#       change(control, t);
#       t.apply();
#       new SurfaceControl.Transaction().setBuffer(control, picture()).apply();         // gives the first one back
#     }
#     @Override public void accept(SyncFence fence) {
#       Log.i("native-surface", "tampon de Java rendu : " + (fence.isValid() && fence.awaitForever()));
#     }
#     @Override public void surfaceCreated(SurfaceHolder holder) {}
#     @Override public void surfaceDestroyed(SurfaceHolder holder) {}
#     @Override public void surfaceRedrawNeeded(SurfaceHolder holder) {}
#   }

.class public Lcom/anyandroid/samples/nativesurface/MainActivity;
.super Landroid/app/Activity;
.source "MainActivity.java"
.implements Landroid/view/SurfaceHolder$Callback2;
.implements Ljava/util/function/Consumer;

.field private drawn:Z

.method static constructor <clinit>()V
    .registers 1
    const-string v0, "nativesurface"
    invoke-static {v0}, Ljava/lang/System;->loadLibrary(Ljava/lang/String;)V
    return-void
.end method

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method private static native draw(Landroid/view/Surface;)V
.end method

.method private static native fill(Landroid/hardware/HardwareBuffer;)V
.end method

.method private static native change(Landroid/view/SurfaceControl;Landroid/view/SurfaceControl$Transaction;)V
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 3
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    invoke-virtual {p0}, Lcom/anyandroid/samples/nativesurface/MainActivity;->getWindow()Landroid/view/Window;
    move-result-object v0
    invoke-virtual {v0, p0}, Landroid/view/Window;->takeSurface(Landroid/view/SurfaceHolder$Callback2;)V
    return-void
.end method

.method private static picture()Landroid/hardware/HardwareBuffer;
    .registers 6
    const/16 v0, 0x40
    const/16 v1, 0x20
    const/4 v2, 0x1
    const/4 v3, 0x1
    const-wide/16 v4, 0x933
    invoke-static/range {v0 .. v5}, Landroid/hardware/HardwareBuffer;->create(IIIIJ)Landroid/hardware/HardwareBuffer;
    move-result-object v0
    invoke-static {v0}, Lcom/anyandroid/samples/nativesurface/MainActivity;->fill(Landroid/hardware/HardwareBuffer;)V
    return-object v0
.end method

.method public surfaceChanged(Landroid/view/SurfaceHolder;III)V
    .registers 13
    iget-boolean v0, p0, Lcom/anyandroid/samples/nativesurface/MainActivity;->drawn:Z
    if-eqz v0, :first
    return-void
    :first
    const/4 v0, 0x1
    iput-boolean v0, p0, Lcom/anyandroid/samples/nativesurface/MainActivity;->drawn:Z
    invoke-interface {p1}, Landroid/view/SurfaceHolder;->getSurface()Landroid/view/Surface;
    move-result-object v0
    invoke-static {v0}, Lcom/anyandroid/samples/nativesurface/MainActivity;->draw(Landroid/view/Surface;)V
    # v6: control, v7: transaction
    new-instance v0, Landroid/view/SurfaceControl$Builder;
    invoke-direct {v0}, Landroid/view/SurfaceControl$Builder;-><init>()V
    const-string v1, "java"
    invoke-virtual {v0, v1}, Landroid/view/SurfaceControl$Builder;->setName(Ljava/lang/String;)Landroid/view/SurfaceControl$Builder;
    move-result-object v0
    invoke-virtual {v0}, Landroid/view/SurfaceControl$Builder;->build()Landroid/view/SurfaceControl;
    move-result-object v6
    invoke-virtual {p0}, Lcom/anyandroid/samples/nativesurface/MainActivity;->getWindow()Landroid/view/Window;
    move-result-object v0
    invoke-virtual {v0}, Landroid/view/Window;->getRootSurfaceControl()Landroid/view/AttachedSurfaceControl;
    move-result-object v0
    invoke-interface {v0, v6}, Landroid/view/AttachedSurfaceControl;->buildReparentTransaction(Landroid/view/SurfaceControl;)Landroid/view/SurfaceControl$Transaction;
    move-result-object v7
    move-object v0, v7
    move-object v1, v6
    invoke-static {}, Lcom/anyandroid/samples/nativesurface/MainActivity;->picture()Landroid/hardware/HardwareBuffer;
    move-result-object v2
    const/4 v3, 0x0
    move-object v4, p0
    invoke-virtual/range {v0 .. v4}, Landroid/view/SurfaceControl$Transaction;->setBuffer(Landroid/view/SurfaceControl;Landroid/hardware/HardwareBuffer;Landroid/hardware/SyncFence;Ljava/util/function/Consumer;)Landroid/view/SurfaceControl$Transaction;
    new-instance v0, Landroid/graphics/Rect;
    const/4 v1, 0x0
    const/16 v2, 0x40
    const/16 v3, 0x10
    invoke-direct {v0, v1, v1, v2, v3}, Landroid/graphics/Rect;-><init>(IIII)V
    invoke-virtual {v7, v6, v0}, Landroid/view/SurfaceControl$Transaction;->setCrop(Landroid/view/SurfaceControl;Landroid/graphics/Rect;)Landroid/view/SurfaceControl$Transaction;
    const/high16 v0, 0x44160000
    const/high16 v1, 0x44af0000
    invoke-virtual {v7, v6, v0, v1}, Landroid/view/SurfaceControl$Transaction;->setPosition(Landroid/view/SurfaceControl;FF)Landroid/view/SurfaceControl$Transaction;
    const/high16 v0, 0x40a00000
    invoke-virtual {v7, v6, v0, v0}, Landroid/view/SurfaceControl$Transaction;->setScale(Landroid/view/SurfaceControl;FF)Landroid/view/SurfaceControl$Transaction;
    const/4 v0, 0x1
    invoke-virtual {v7, v6, v0}, Landroid/view/SurfaceControl$Transaction;->setVisibility(Landroid/view/SurfaceControl;Z)Landroid/view/SurfaceControl$Transaction;
    invoke-static {v6, v7}, Lcom/anyandroid/samples/nativesurface/MainActivity;->change(Landroid/view/SurfaceControl;Landroid/view/SurfaceControl$Transaction;)V
    invoke-virtual {v7}, Landroid/view/SurfaceControl$Transaction;->apply()V
    new-instance v0, Landroid/view/SurfaceControl$Transaction;
    invoke-direct {v0}, Landroid/view/SurfaceControl$Transaction;-><init>()V
    invoke-static {}, Lcom/anyandroid/samples/nativesurface/MainActivity;->picture()Landroid/hardware/HardwareBuffer;
    move-result-object v1
    invoke-virtual {v0, v6, v1}, Landroid/view/SurfaceControl$Transaction;->setBuffer(Landroid/view/SurfaceControl;Landroid/hardware/HardwareBuffer;)Landroid/view/SurfaceControl$Transaction;
    invoke-virtual {v0}, Landroid/view/SurfaceControl$Transaction;->apply()V
    return-void
.end method

.method public accept(Ljava/lang/Object;)V
    .registers 4
    check-cast p1, Landroid/hardware/SyncFence;
    invoke-virtual {p1}, Landroid/hardware/SyncFence;->isValid()Z
    move-result v0
    if-eqz v0, :said
    invoke-virtual {p1}, Landroid/hardware/SyncFence;->awaitForever()Z
    move-result v0
    :said
    invoke-static {v0}, Ljava/lang/String;->valueOf(Z)Ljava/lang/String;
    move-result-object v0
    const-string v1, "tampon de Java rendu : "
    invoke-virtual {v1, v0}, Ljava/lang/String;->concat(Ljava/lang/String;)Ljava/lang/String;
    move-result-object v0
    const-string v1, "native-surface"
    invoke-static {v1, v0}, Landroid/util/Log;->i(Ljava/lang/String;Ljava/lang/String;)I
    return-void
.end method

.method public surfaceCreated(Landroid/view/SurfaceHolder;)V
    .registers 2
    return-void
.end method

.method public surfaceDestroyed(Landroid/view/SurfaceHolder;)V
    .registers 2
    return-void
.end method

.method public surfaceRedrawNeeded(Landroid/view/SurfaceHolder;)V
    .registers 2
    return-void
.end method
