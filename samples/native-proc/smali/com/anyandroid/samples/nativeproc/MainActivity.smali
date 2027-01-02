# Équivalent Java :
#
#   public class MainActivity extends Activity {
#     static { System.loadLibrary("nativeproc"); }
#     // Whether /proc and /sys say what the rest of the system says; `tid` is this thread's, as Java has it.
#     private static native boolean check(int tid, int processors);
#
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       boolean good = check(Process.myTid(), Runtime.getRuntime().availableProcessors());
#       View view = new View(this);
#       view.setBackgroundColor(good ? 0xFF00FF00 : 0xFFFF0000);
#       setContentView(view);
#     }
#   }

.class public Lcom/anyandroid/samples/nativeproc/MainActivity;
.super Landroid/app/Activity;
.source "MainActivity.java"

.method static constructor <clinit>()V
    .registers 1
    const-string v0, "nativeproc"
    invoke-static {v0}, Ljava/lang/System;->loadLibrary(Ljava/lang/String;)V
    return-void
.end method

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method private static native check(II)Z
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 6
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    invoke-static {}, Landroid/os/Process;->myTid()I
    move-result v0
    invoke-static {}, Ljava/lang/Runtime;->getRuntime()Ljava/lang/Runtime;
    move-result-object v1
    invoke-virtual {v1}, Ljava/lang/Runtime;->availableProcessors()I
    move-result v1
    invoke-static {v0, v1}, Lcom/anyandroid/samples/nativeproc/MainActivity;->check(II)Z
    move-result v0
    new-instance v1, Landroid/view/View;
    invoke-direct {v1, p0}, Landroid/view/View;-><init>(Landroid/content/Context;)V
    const v2, -0x10000
    if-eqz v0, :colour
    const v2, -0xff0100
    :colour
    invoke-virtual {v1, v2}, Landroid/view/View;->setBackgroundColor(I)V
    invoke-virtual {p0, v1}, Lcom/anyandroid/samples/nativeproc/MainActivity;->setContentView(Landroid/view/View;)V
    return-void
.end method
