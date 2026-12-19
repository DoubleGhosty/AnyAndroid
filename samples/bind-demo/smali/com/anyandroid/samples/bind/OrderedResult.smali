# Équivalent Java :
#
#   // Récepteur du résultat de la diffusion ordonnée, dans le premier processus.
#   class OrderedResult extends BroadcastReceiver {
#     final MainActivity activity; final ServiceConnection conn;
#     @Override public void onReceive(Context context, Intent intent) {
#       System.out.println("diffusion ordonnée : " + getResultData());
#       // Le curseur du fournisseur de « :remote » (CursorWindow d'un autre processus).
#       Cursor c = activity.getContentResolver().query(
#           Uri.parse("content://com.anyandroid.samples.bind.remote/x"), null, null, null, null);
#       System.out.println("curseur distant : " + c.getCount() + " lignes");
#       while (c.moveToNext()) System.out.println("curseur distant : " + c.getString(0) + " = " + c.getString(1));
#       c.close();
#       // Le fichier qu'il rend (openFile) : un descripteur venu de « :remote ».
#       // Un fichier, un tube et une paire de sockets venus de « :remote » (readRemote : lit
#       // content://…remote/<segment> par openInputStream et l'écrit après l'étiquette).
#       readRemote(System.out, "fichier", "fichier distant : ");
#       readRemote(System.out, "tube", "tube distant : ");
#       readRemote(System.out, "prise", "prise distante : ");
#       activity.unbindService(conn);
#       System.out.println("unbindService distant");
#       // Une diffusion de premier plan vers un récepteur trop lent de « :remote ».
#       activity.sendOrderedBroadcast(new Intent("com.anyandroid.samples.bind.SLOW")
#           .setPackage(activity.getPackageName()).addFlags(Intent.FLAG_RECEIVER_FOREGROUND),
#           null, new SlowResult(), null, 0, "départ", null);
#     }
#   }
.class public Lcom/anyandroid/samples/bind/OrderedResult;
.super Landroid/content/BroadcastReceiver;
.source "OrderedResult.java"

.field final activity:Lcom/anyandroid/samples/bind/MainActivity;
.field final conn:Landroid/content/ServiceConnection;

.method constructor <init>(Lcom/anyandroid/samples/bind/MainActivity;Landroid/content/ServiceConnection;)V
    .registers 3
    invoke-direct {p0}, Landroid/content/BroadcastReceiver;-><init>()V
    iput-object p1, p0, Lcom/anyandroid/samples/bind/OrderedResult;->activity:Lcom/anyandroid/samples/bind/MainActivity;
    iput-object p2, p0, Lcom/anyandroid/samples/bind/OrderedResult;->conn:Landroid/content/ServiceConnection;
    return-void
.end method

.method public onReceive(Landroid/content/Context;Landroid/content/Intent;)V
    .registers 6
    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    const-string v1, "diffusion ordonnée : "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {p0}, Landroid/content/BroadcastReceiver;->getResultData()Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    sget-object v2, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v2, v0}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    invoke-direct {p0, v2}, Lcom/anyandroid/samples/bind/OrderedResult;->queryRemote(Ljava/io/PrintStream;)V
    const-string v0, "fichier"
    const-string v1, "fichier distant : "
    invoke-direct {p0, v2, v0, v1}, Lcom/anyandroid/samples/bind/OrderedResult;->readRemote(Ljava/io/PrintStream;Ljava/lang/String;Ljava/lang/String;)V
    const-string v0, "tube"
    const-string v1, "tube distant : "
    invoke-direct {p0, v2, v0, v1}, Lcom/anyandroid/samples/bind/OrderedResult;->readRemote(Ljava/io/PrintStream;Ljava/lang/String;Ljava/lang/String;)V
    const-string v0, "prise"
    const-string v1, "prise distante : "
    invoke-direct {p0, v2, v0, v1}, Lcom/anyandroid/samples/bind/OrderedResult;->readRemote(Ljava/io/PrintStream;Ljava/lang/String;Ljava/lang/String;)V
    iget-object v0, p0, Lcom/anyandroid/samples/bind/OrderedResult;->activity:Lcom/anyandroid/samples/bind/MainActivity;
    iget-object v1, p0, Lcom/anyandroid/samples/bind/OrderedResult;->conn:Landroid/content/ServiceConnection;
    invoke-virtual {v0, v1}, Lcom/anyandroid/samples/bind/MainActivity;->unbindService(Landroid/content/ServiceConnection;)V
    const-string v0, "unbindService distant"
    invoke-virtual {v2, v0}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    invoke-direct {p0}, Lcom/anyandroid/samples/bind/OrderedResult;->sendSlow()V
    return-void
.end method

.method private queryRemote(Ljava/io/PrintStream;)V
    .registers 10
    iget-object v0, p0, Lcom/anyandroid/samples/bind/OrderedResult;->activity:Lcom/anyandroid/samples/bind/MainActivity;
    invoke-virtual {v0}, Lcom/anyandroid/samples/bind/MainActivity;->getContentResolver()Landroid/content/ContentResolver;
    move-result-object v0
    const-string v1, "content://com.anyandroid.samples.bind.remote/x"
    invoke-static {v1}, Landroid/net/Uri;->parse(Ljava/lang/String;)Landroid/net/Uri;
    move-result-object v1
    const/4 v2, 0x0
    const/4 v3, 0x0
    const/4 v4, 0x0
    const/4 v5, 0x0
    invoke-virtual/range {v0 .. v5}, Landroid/content/ContentResolver;->query(Landroid/net/Uri;[Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;Ljava/lang/String;)Landroid/database/Cursor;
    move-result-object v0
    new-instance v1, Ljava/lang/StringBuilder;
    invoke-direct {v1}, Ljava/lang/StringBuilder;-><init>()V
    const-string v2, "curseur distant : "
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-interface {v0}, Landroid/database/Cursor;->getCount()I
    move-result v2
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v2, " lignes"
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v1
    invoke-virtual {p1, v1}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    :loop
    invoke-interface {v0}, Landroid/database/Cursor;->moveToNext()Z
    move-result v1
    if-eqz v1, :done
    new-instance v1, Ljava/lang/StringBuilder;
    invoke-direct {v1}, Ljava/lang/StringBuilder;-><init>()V
    const-string v2, "curseur distant : "
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const/4 v2, 0x0
    invoke-interface {v0, v2}, Landroid/database/Cursor;->getString(I)Ljava/lang/String;
    move-result-object v2
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const-string v2, " = "
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const/4 v2, 0x1
    invoke-interface {v0, v2}, Landroid/database/Cursor;->getString(I)Ljava/lang/String;
    move-result-object v2
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v1
    invoke-virtual {p1, v1}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    goto :loop
    :done
    invoke-interface {v0}, Landroid/database/Cursor;->close()V
    return-void
.end method

.method private readRemote(Ljava/io/PrintStream;Ljava/lang/String;Ljava/lang/String;)V
    .registers 9
    iget-object v0, p0, Lcom/anyandroid/samples/bind/OrderedResult;->activity:Lcom/anyandroid/samples/bind/MainActivity;
    invoke-virtual {v0}, Lcom/anyandroid/samples/bind/MainActivity;->getContentResolver()Landroid/content/ContentResolver;
    move-result-object v0
    new-instance v1, Ljava/lang/StringBuilder;
    invoke-direct {v1}, Ljava/lang/StringBuilder;-><init>()V
    const-string v2, "content://com.anyandroid.samples.bind.remote/"
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v1, p2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v1
    invoke-static {v1}, Landroid/net/Uri;->parse(Ljava/lang/String;)Landroid/net/Uri;
    move-result-object v1
    :try_start
    invoke-virtual {v0, v1}, Landroid/content/ContentResolver;->openInputStream(Landroid/net/Uri;)Ljava/io/InputStream;
    move-result-object v0
    const/16 v1, 0xc8
    new-array v1, v1, [B
    invoke-virtual {v0, v1}, Ljava/io/InputStream;->read([B)I
    move-result v2
    invoke-virtual {v0}, Ljava/io/InputStream;->close()V
    :try_end
    .catch Ljava/io/IOException; {:try_start .. :try_end} :failed
    new-instance v0, Ljava/lang/String;
    const/4 v3, 0x0
    sget-object v4, Ljava/nio/charset/StandardCharsets;->UTF_8:Ljava/nio/charset/Charset;
    invoke-direct {v0, v1, v3, v2, v4}, Ljava/lang/String;-><init>([BIILjava/nio/charset/Charset;)V
    new-instance v1, Ljava/lang/StringBuilder;
    invoke-direct {v1}, Ljava/lang/StringBuilder;-><init>()V
    move-object v2, p3
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v1, v0}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-virtual {p1, v0}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
    :failed
    move-exception v0
    new-instance v1, Ljava/lang/StringBuilder;
    invoke-direct {v1}, Ljava/lang/StringBuilder;-><init>()V
    move-object v2, p3
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v1, v0}, Ljava/lang/StringBuilder;->append(Ljava/lang/Object;)Ljava/lang/StringBuilder;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-virtual {p1, v0}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method

.method private sendSlow()V
    .registers 9
    iget-object v0, p0, Lcom/anyandroid/samples/bind/OrderedResult;->activity:Lcom/anyandroid/samples/bind/MainActivity;
    new-instance v1, Landroid/content/Intent;
    const-string v2, "com.anyandroid.samples.bind.SLOW"
    invoke-direct {v1, v2}, Landroid/content/Intent;-><init>(Ljava/lang/String;)V
    invoke-virtual {v0}, Lcom/anyandroid/samples/bind/MainActivity;->getPackageName()Ljava/lang/String;
    move-result-object v2
    invoke-virtual {v1, v2}, Landroid/content/Intent;->setPackage(Ljava/lang/String;)Landroid/content/Intent;
    const/high16 v2, 0x10000000
    invoke-virtual {v1, v2}, Landroid/content/Intent;->addFlags(I)Landroid/content/Intent;
    new-instance v3, Lcom/anyandroid/samples/bind/SlowResult;
    invoke-direct {v3}, Lcom/anyandroid/samples/bind/SlowResult;-><init>()V
    const/4 v2, 0x0
    const/4 v4, 0x0
    const/4 v5, 0x0
    const-string v6, "départ"
    const/4 v7, 0x0
    invoke-virtual/range {v0 .. v7}, Lcom/anyandroid/samples/bind/MainActivity;->sendOrderedBroadcast(Landroid/content/Intent;Ljava/lang/String;Landroid/content/BroadcastReceiver;Landroid/os/Handler;ILjava/lang/String;Landroid/os/Bundle;)V
    return-void
.end method
