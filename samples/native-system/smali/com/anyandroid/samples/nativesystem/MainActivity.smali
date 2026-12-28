# Équivalent Java :
#
#   public class MainActivity extends Activity {
#     static { System.loadLibrary("nativesystem"); }
#     // Whether libandroid and Java agree; `memory` has 42 in its first byte, `obbs` is the application's OBB folder.
#     private static native boolean check(Set<Font> fonts, SharedMemory memory, String obbs);
#
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       boolean good = false;
#       try {
#         SharedMemory memory = SharedMemory.create("natif", 5000);
#         memory.mapReadWrite().put(0, (byte) 42);
#         good = check(SystemFonts.getAvailableFonts(), memory, getObbDir().getPath());
#       } catch (ErrnoException e) {
#         Log.e("native-system", "SharedMemory", e);
#       }
#       View view = new View(this);
#       view.setBackgroundColor(good ? 0xFF00FF00 : 0xFFFF0000);
#       setContentView(view);
#     }
#   }

.class public Lcom/anyandroid/samples/nativesystem/MainActivity;
.super Landroid/app/Activity;
.source "MainActivity.java"

.method static constructor <clinit>()V
    .registers 1
    const-string v0, "nativesystem"
    invoke-static {v0}, Ljava/lang/System;->loadLibrary(Ljava/lang/String;)V
    return-void
.end method

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method private static native check(Ljava/util/Set;Landroid/os/SharedMemory;Ljava/lang/String;)Z
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 8
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    const/4 v0, 0x0
    :try_start
    const-string v1, "natif"
    const/16 v2, 0x1388
    invoke-static {v1, v2}, Landroid/os/SharedMemory;->create(Ljava/lang/String;I)Landroid/os/SharedMemory;
    move-result-object v1
    invoke-virtual {v1}, Landroid/os/SharedMemory;->mapReadWrite()Ljava/nio/ByteBuffer;
    move-result-object v2
    const/4 v3, 0x0
    const/16 v4, 0x2a
    invoke-virtual {v2, v3, v4}, Ljava/nio/ByteBuffer;->put(IB)Ljava/nio/ByteBuffer;
    invoke-static {}, Landroid/graphics/fonts/SystemFonts;->getAvailableFonts()Ljava/util/Set;
    move-result-object v2
    invoke-virtual {p0}, Lcom/anyandroid/samples/nativesystem/MainActivity;->getObbDir()Ljava/io/File;
    move-result-object v3
    invoke-virtual {v3}, Ljava/io/File;->getPath()Ljava/lang/String;
    move-result-object v3
    invoke-static {v2, v1, v3}, Lcom/anyandroid/samples/nativesystem/MainActivity;->check(Ljava/util/Set;Landroid/os/SharedMemory;Ljava/lang/String;)Z
    move-result v0
    :try_end
    .catch Landroid/system/ErrnoException; {:try_start .. :try_end} :failed
    goto :show
    :failed
    move-exception v1
    const-string v2, "native-system"
    const-string v3, "SharedMemory"
    invoke-static {v2, v3, v1}, Landroid/util/Log;->e(Ljava/lang/String;Ljava/lang/String;Ljava/lang/Throwable;)I
    :show
    new-instance v1, Landroid/view/View;
    invoke-direct {v1, p0}, Landroid/view/View;-><init>(Landroid/content/Context;)V
    const v2, -0x10000
    if-eqz v0, :colour
    const v2, -0xff0100
    :colour
    invoke-virtual {v1, v2}, Landroid/view/View;->setBackgroundColor(I)V
    invoke-virtual {p0, v1}, Lcom/anyandroid/samples/nativesystem/MainActivity;->setContentView(Landroid/view/View;)V
    return-void
.end method
