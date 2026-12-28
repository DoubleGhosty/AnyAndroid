# Équivalent Java :
#
#   public class MainActivity extends Activity {
#     static { System.loadLibrary("native"); }
#     private static native int add(int a, int b);             // RegisterNatives (JNI_OnLoad)
#     private static native String stringFromJNI(int value);   // Java_..._stringFromJNI
#     private static native long allocate();
#     private static native void release(long block);
#     @CriticalNative                                          // neither JNIEnv nor class
#     private static native long critical(long a, int b, long c, float d, double e, int f, int g, int h, long i, int j);
#     private static native long many(double a1, … double a10, long a11, … long a34, float last);   // called by stringFromJNI
#
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       long block = allocate();                               // a pointer of malloc
#       Memory.pokeInt(block + 4, Memory.peekInt(block, false) + 1, false);   // libcore.io.Memory
#       release(block);                                          // logs both, frees
#       critical(10000000000L, -2, 3, 0.5f, 0.25, 4, 5, 6, 20000000000L, -7);
#       TextView text = new TextView(this);
#       text.setText(stringFromJNI(add(40, 2)));
#       setContentView(text);
#     }
#   }

.class public Lcom/anyandroid/samples/nativelib/MainActivity;
.super Landroid/app/Activity;
.source "MainActivity.java"

.method static constructor <clinit>()V
    .registers 1
    const-string v0, "native"
    invoke-static {v0}, Ljava/lang/System;->loadLibrary(Ljava/lang/String;)V
    return-void
.end method

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method private static native add(II)I
.end method

.method private static native stringFromJNI(I)Ljava/lang/String;
.end method

.method private static native critical(JIJFDIIIJI)J
    .annotation build Ldalvik/annotation/optimization/CriticalNative;
    .end annotation
.end method

.method private static native many(DDDDDDDDDDJJJJJJJJJJJJJJJJJJJJJJJJF)J
.end method

.method private static native allocate()J
.end method

.method private static native release(J)V
.end method

.method private useBlock()V
    .registers 8
    invoke-static {}, Lcom/anyandroid/samples/nativelib/MainActivity;->allocate()J
    move-result-wide v0
    const/4 v5, 0x0
    invoke-static {v0, v1, v5}, Llibcore/io/Memory;->peekInt(JZ)I
    move-result v4
    add-int/lit8 v4, v4, 0x1
    const-wide/16 v2, 0x4
    add-long/2addr v2, v0
    invoke-static {v2, v3, v4, v5}, Llibcore/io/Memory;->pokeInt(JIZ)V
    invoke-static {v0, v1}, Lcom/anyandroid/samples/nativelib/MainActivity;->release(J)V
    return-void
.end method

.method private callCritical()V
    .registers 15
    const-wide v0, 0x2540be400L
    const/4 v2, -0x2
    const-wide/16 v3, 0x3
    const/high16 v5, 0x3f000000
    const-wide/high16 v6, 0x3fd0000000000000L
    const/4 v8, 0x4
    const/4 v9, 0x5
    const/4 v10, 0x6
    const-wide v11, 0x4a817c800L
    const/4 v13, -0x7
    invoke-static/range {v0 .. v13}, Lcom/anyandroid/samples/nativelib/MainActivity;->critical(JIJFDIIIJI)J
    return-void
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 5
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    invoke-direct {p0}, Lcom/anyandroid/samples/nativelib/MainActivity;->useBlock()V
    invoke-direct {p0}, Lcom/anyandroid/samples/nativelib/MainActivity;->callCritical()V
    new-instance v0, Landroid/widget/TextView;
    invoke-direct {v0, p0}, Landroid/widget/TextView;-><init>(Landroid/content/Context;)V
    const/16 v1, 0x28
    const/4 v2, 0x2
    invoke-static {v1, v2}, Lcom/anyandroid/samples/nativelib/MainActivity;->add(II)I
    move-result v1
    invoke-static {v1}, Lcom/anyandroid/samples/nativelib/MainActivity;->stringFromJNI(I)Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Landroid/widget/TextView;->setText(Ljava/lang/CharSequence;)V
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/nativelib/MainActivity;->setContentView(Landroid/view/View;)V
    return-void
.end method
