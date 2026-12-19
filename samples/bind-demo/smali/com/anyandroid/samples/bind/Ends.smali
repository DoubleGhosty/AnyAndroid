# Équivalent Java :
#
#   // Un tube (createPipe) ou une paire de sockets (createSocketPair) : une ligne écrite dans un
#   // bout, refermé ; l'autre bout est rendu (il part dans un Parcel vers un autre processus).
#   final class Ends {
#     static ParcelFileDescriptor written(String what, String process) throws FileNotFoundException {
#       try {
#         ParcelFileDescriptor[] p = "tube".equals(what) ? ParcelFileDescriptor.createPipe()
#             : ParcelFileDescriptor.createSocketPair();
#         try (OutputStream out = new ParcelFileDescriptor.AutoCloseOutputStream(p[1])) {
#           out.write(("message de " + process).getBytes(StandardCharsets.UTF_8));
#         }
#         return p[0];
#       } catch (IOException e) { throw new FileNotFoundException(e.toString()); }
#     }
#   }
.class final Lcom/anyandroid/samples/bind/Ends;
.super Ljava/lang/Object;
.source "Ends.java"

.method static written(Ljava/lang/String;Ljava/lang/String;)Landroid/os/ParcelFileDescriptor;
    .registers 7
    :try_start
    const-string v0, "tube"
    invoke-virtual {v0, p0}, Ljava/lang/String;->equals(Ljava/lang/Object;)Z
    move-result v0
    if-eqz v0, :pair
    invoke-static {}, Landroid/os/ParcelFileDescriptor;->createPipe()[Landroid/os/ParcelFileDescriptor;
    move-result-object v0
    goto :made
    :pair
    invoke-static {}, Landroid/os/ParcelFileDescriptor;->createSocketPair()[Landroid/os/ParcelFileDescriptor;
    move-result-object v0
    :made
    new-instance v1, Landroid/os/ParcelFileDescriptor$AutoCloseOutputStream;
    const/4 v2, 0x1
    aget-object v2, v0, v2
    invoke-direct {v1, v2}, Landroid/os/ParcelFileDescriptor$AutoCloseOutputStream;-><init>(Landroid/os/ParcelFileDescriptor;)V
    new-instance v2, Ljava/lang/StringBuilder;
    invoke-direct {v2}, Ljava/lang/StringBuilder;-><init>()V
    const-string v3, "message de "
    invoke-virtual {v2, v3}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v2, p1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v2}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v2
    sget-object v3, Ljava/nio/charset/StandardCharsets;->UTF_8:Ljava/nio/charset/Charset;
    invoke-virtual {v2, v3}, Ljava/lang/String;->getBytes(Ljava/nio/charset/Charset;)[B
    move-result-object v2
    invoke-virtual {v1, v2}, Ljava/io/OutputStream;->write([B)V
    invoke-virtual {v1}, Ljava/io/OutputStream;->close()V
    const/4 v1, 0x0
    aget-object v0, v0, v1
    return-object v0
    :try_end
    .catch Ljava/io/IOException; {:try_start .. :try_end} :failed
    :failed
    move-exception v0
    new-instance v1, Ljava/io/FileNotFoundException;
    invoke-virtual {v0}, Ljava/lang/Object;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-direct {v1, v0}, Ljava/io/FileNotFoundException;-><init>(Ljava/lang/String;)V
    throw v1
.end method
