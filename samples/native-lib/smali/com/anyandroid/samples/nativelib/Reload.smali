# Équivalent Java :
#
#   class Reload {
#     // Appelée par un fil natif que JNI_OnLoad a lancé, avant la fin de JNI_OnLoad : ce second
#     // chargement attend cette fin (Runtime.load0 n'est pas synchronized).
#     static void again() {
#       System.load(((BaseDexClassLoader) Reload.class.getClassLoader()).findLibrary("native"));
#     }
#   }

.class Lcom/anyandroid/samples/nativelib/Reload;
.super Ljava/lang/Object;
.source "Reload.java"

.method static again()V
    .registers 2
    const-class v0, Lcom/anyandroid/samples/nativelib/Reload;
    invoke-virtual {v0}, Ljava/lang/Class;->getClassLoader()Ljava/lang/ClassLoader;
    move-result-object v0
    check-cast v0, Ldalvik/system/BaseDexClassLoader;
    const-string v1, "native"
    invoke-virtual {v0, v1}, Ldalvik/system/BaseDexClassLoader;->findLibrary(Ljava/lang/String;)Ljava/lang/String;
    move-result-object v0
    invoke-static {v0}, Ljava/lang/System;->load(Ljava/lang/String;)V
    return-void
.end method
