# Le toucher qui ouvre l'activité suivante : a.startActivity(new Intent(a, next)).

.class final Lcom/anyandroid/samples/rotation/Util$Open;
.super Ljava/lang/Object;
.implements Landroid/view/View$OnClickListener;
.source "Util.java"

.field private final a:Landroid/app/Activity;
.field private final next:Ljava/lang/Class;

.method constructor <init>(Landroid/app/Activity;Ljava/lang/Class;)V
    .registers 3
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    iput-object p1, p0, Lcom/anyandroid/samples/rotation/Util$Open;->a:Landroid/app/Activity;
    iput-object p2, p0, Lcom/anyandroid/samples/rotation/Util$Open;->next:Ljava/lang/Class;
    return-void
.end method

.method public onClick(Landroid/view/View;)V
    .registers 5
    new-instance v0, Landroid/content/Intent;
    iget-object v1, p0, Lcom/anyandroid/samples/rotation/Util$Open;->a:Landroid/app/Activity;
    iget-object v2, p0, Lcom/anyandroid/samples/rotation/Util$Open;->next:Ljava/lang/Class;
    invoke-direct {v0, v1, v2}, Landroid/content/Intent;-><init>(Landroid/content/Context;Ljava/lang/Class;)V
    invoke-virtual {v1, v0}, Landroid/app/Activity;->startActivity(Landroid/content/Intent;)V
    return-void
.end method
