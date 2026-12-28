.class public Lcom/anyandroid/samples/webkit/Handler;
.super Ljava/lang/Object;
.implements Ljava/lang/reflect/InvocationHandler;
.source "Handler.java"

# A handler of the application's own class loader, as those the library gives the WebView: it hands
# the call over to another one.

.field private final target:Ljava/lang/reflect/InvocationHandler;

.method public constructor <init>(Ljava/lang/reflect/InvocationHandler;)V
    .registers 2
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    iput-object p1, p0, Lcom/anyandroid/samples/webkit/Handler;->target:Ljava/lang/reflect/InvocationHandler;
    return-void
.end method

.method public invoke(Ljava/lang/Object;Ljava/lang/reflect/Method;[Ljava/lang/Object;)Ljava/lang/Object;
    .registers 5
    iget-object v0, p0, Lcom/anyandroid/samples/webkit/Handler;->target:Ljava/lang/reflect/InvocationHandler;
    invoke-interface {v0, p1, p2, p3}, Ljava/lang/reflect/InvocationHandler;->invoke(Ljava/lang/Object;Ljava/lang/reflect/Method;[Ljava/lang/Object;)Ljava/lang/Object;
    move-result-object v0
    return-object v0
.end method
