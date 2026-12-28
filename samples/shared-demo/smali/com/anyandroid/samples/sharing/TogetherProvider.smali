# Équivalent Java : public class TogetherProvider extends NoteProvider {}
# Le même fournisseur, dans un processus que les deux applications nomment pareil (android:process).
.class public Lcom/anyandroid/samples/sharing/TogetherProvider;
.super Lcom/anyandroid/samples/sharing/NoteProvider;
.source "TogetherProvider.java"

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Lcom/anyandroid/samples/sharing/NoteProvider;-><init>()V
    return-void
.end method
