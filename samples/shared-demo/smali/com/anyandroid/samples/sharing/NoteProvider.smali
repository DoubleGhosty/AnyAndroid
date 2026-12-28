# Équivalent Java :
#
#   // Écrit ou lit note.txt dans le dossier de données du paquet nommé, le sien ou celui d'un autre :
#   // seule une identité partagée (android:sharedUserId) ouvre celui d'un autre.
#   public class NoteProvider extends ContentProvider {
#     @Override public Bundle call(String method, String arg, Bundle extras) {
#       Bundle out = new Bundle();
#       out.putInt("pid", Process.myPid());
#       out.putInt("uid", Process.myUid());
#       try {
#         Context c = getContext().createPackageContext(arg, 0);
#         if (method.equals("write")) {
#           FileOutputStream o = c.openFileOutput("note.txt", 0);
#           o.write(extras.getString("note").getBytes());
#           o.close();
#         }
#         FileInputStream i = c.openFileInput("note.txt");
#         byte[] b = new byte[100];
#         int n = i.read(b);
#         i.close();
#         out.putString("note", new String(b, 0, n));
#       } catch (Exception e) {
#         out.putString("note", e.getClass().getSimpleName());
#       }
#       return out;
#     }
#     // onCreate rend true ; query, getType, insert, delete et update ne font rien.
#   }
.class public Lcom/anyandroid/samples/sharing/NoteProvider;
.super Landroid/content/ContentProvider;
.source "NoteProvider.java"

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/content/ContentProvider;-><init>()V
    return-void
.end method

.method public onCreate()Z
    .registers 2
    const/4 v0, 0x1
    return v0
.end method

.method public call(Ljava/lang/String;Ljava/lang/String;Landroid/os/Bundle;)Landroid/os/Bundle;
    .registers 12
    new-instance v0, Landroid/os/Bundle;
    invoke-direct {v0}, Landroid/os/Bundle;-><init>()V
    const-string v1, "pid"
    invoke-static {}, Landroid/os/Process;->myPid()I
    move-result v2
    invoke-virtual {v0, v1, v2}, Landroid/os/Bundle;->putInt(Ljava/lang/String;I)V
    const-string v1, "uid"
    invoke-static {}, Landroid/os/Process;->myUid()I
    move-result v2
    invoke-virtual {v0, v1, v2}, Landroid/os/Bundle;->putInt(Ljava/lang/String;I)V
    :try_start_0
    invoke-virtual {p0}, Lcom/anyandroid/samples/sharing/NoteProvider;->getContext()Landroid/content/Context;
    move-result-object v1
    const/4 v2, 0x0
    invoke-virtual {v1, p2, v2}, Landroid/content/Context;->createPackageContext(Ljava/lang/String;I)Landroid/content/Context;
    move-result-object v1
    const-string v3, "write"
    invoke-virtual {p1, v3}, Ljava/lang/String;->equals(Ljava/lang/Object;)Z
    move-result v3
    if-eqz v3, :lire
    const-string v3, "note.txt"
    invoke-virtual {v1, v3, v2}, Landroid/content/Context;->openFileOutput(Ljava/lang/String;I)Ljava/io/FileOutputStream;
    move-result-object v3
    const-string v4, "note"
    invoke-virtual {p3, v4}, Landroid/os/Bundle;->getString(Ljava/lang/String;)Ljava/lang/String;
    move-result-object v4
    invoke-virtual {v4}, Ljava/lang/String;->getBytes()[B
    move-result-object v4
    invoke-virtual {v3, v4}, Ljava/io/FileOutputStream;->write([B)V
    invoke-virtual {v3}, Ljava/io/FileOutputStream;->close()V
    :lire
    const-string v3, "note.txt"
    invoke-virtual {v1, v3}, Landroid/content/Context;->openFileInput(Ljava/lang/String;)Ljava/io/FileInputStream;
    move-result-object v3
    const/16 v4, 0x64
    new-array v4, v4, [B
    invoke-virtual {v3, v4}, Ljava/io/FileInputStream;->read([B)I
    move-result v5
    invoke-virtual {v3}, Ljava/io/FileInputStream;->close()V
    new-instance v6, Ljava/lang/String;
    invoke-direct {v6, v4, v2, v5}, Ljava/lang/String;-><init>([BII)V
    const-string v3, "note"
    invoke-virtual {v0, v3, v6}, Landroid/os/Bundle;->putString(Ljava/lang/String;Ljava/lang/String;)V
    :try_end_0
    .catch Ljava/lang/Exception; {:try_start_0 .. :try_end_0} :refus
    return-object v0
    :refus
    move-exception v1
    invoke-virtual {v1}, Ljava/lang/Object;->getClass()Ljava/lang/Class;
    move-result-object v1
    invoke-virtual {v1}, Ljava/lang/Class;->getSimpleName()Ljava/lang/String;
    move-result-object v1
    const-string v3, "note"
    invoke-virtual {v0, v3, v1}, Landroid/os/Bundle;->putString(Ljava/lang/String;Ljava/lang/String;)V
    return-object v0
.end method

.method public query(Landroid/net/Uri;[Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;Ljava/lang/String;)Landroid/database/Cursor;
    .registers 7
    const/4 v0, 0x0
    return-object v0
.end method

.method public getType(Landroid/net/Uri;)Ljava/lang/String;
    .registers 7
    const/4 v0, 0x0
    return-object v0
.end method

.method public insert(Landroid/net/Uri;Landroid/content/ContentValues;)Landroid/net/Uri;
    .registers 7
    const/4 v0, 0x0
    return-object v0
.end method

.method public delete(Landroid/net/Uri;Ljava/lang/String;[Ljava/lang/String;)I
    .registers 7
    const/4 v0, 0x0
    return v0
.end method

.method public update(Landroid/net/Uri;Landroid/content/ContentValues;Ljava/lang/String;[Ljava/lang/String;)I
    .registers 7
    const/4 v0, 0x0
    return v0
.end method
