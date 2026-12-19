# Équivalent Java :
#
#   // Déclaré avec android:process=":remote" : son curseur arrive au premier processus
#   // par un CursorWindow mis dans un Parcel.
#   public class RemoteProvider extends ContentProvider {
#     @Override public boolean onCreate() { return true; }
#     @Override public Cursor query(Uri uri, String[] projection, String selection, String[] args, String order) {
#       MatrixCursor c = new MatrixCursor(new String[] {"nom", "valeur"});
#       c.addRow(new Object[] {"processus", Application.getProcessName()});
#       c.addRow(new Object[] {"réponse", 42});
#       // WebViewUpdateManager : le service « webviewupdate » du premier processus, sur un
#       // appareil qui a la WebView.
#       if (getContext().getPackageManager().hasSystemFeature(PackageManager.FEATURE_WEBVIEW)) {
#         c.addRow(new Object[] {"webview", WebView.getCurrentWebViewPackage().packageName});
#       }
#       return c;
#     }
#     // Un fichier écrit ici, rendu au premier processus par un descripteur dans un Parcel.
#     @Override public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
#       // « tube » : un tube ; « prise » : une paire de sockets ; écrits ici, lus par l'autre bout.
#       String what = uri.getLastPathSegment();
#       if ("tube".equals(what) || "prise".equals(what)) return Ends.written(what, Application.getProcessName());
#       File f = new File(getContext().getFilesDir(), "distant.txt");
#       try (FileOutputStream out = new FileOutputStream(f)) {
#         out.write(("écrit par " + Application.getProcessName()).getBytes(StandardCharsets.UTF_8));
#       } catch (IOException e) { throw new FileNotFoundException(e.toString()); }
#       return ParcelFileDescriptor.open(f, ParcelFileDescriptor.MODE_READ_ONLY);
#     }
#     @Override public String getType(Uri uri) { return null; }
#     @Override public Uri insert(Uri uri, ContentValues values) { return null; }
#     @Override public int delete(Uri uri, String selection, String[] args) { return 0; }
#     @Override public int update(Uri uri, ContentValues values, String selection, String[] args) { return 0; }
#   }
.class public Lcom/anyandroid/samples/bind/RemoteProvider;
.super Landroid/content/ContentProvider;
.source "RemoteProvider.java"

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

.method public query(Landroid/net/Uri;[Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;Ljava/lang/String;)Landroid/database/Cursor;
    .registers 11
    const/4 v0, 0x2
    new-array v1, v0, [Ljava/lang/String;
    const/4 v2, 0x0
    const-string v3, "nom"
    aput-object v3, v1, v2
    const/4 v2, 0x1
    const-string v3, "valeur"
    aput-object v3, v1, v2
    new-instance v4, Landroid/database/MatrixCursor;
    invoke-direct {v4, v1}, Landroid/database/MatrixCursor;-><init>([Ljava/lang/String;)V
    new-array v1, v0, [Ljava/lang/Object;
    const/4 v2, 0x0
    const-string v3, "processus"
    aput-object v3, v1, v2
    const/4 v2, 0x1
    invoke-static {}, Landroid/app/Application;->getProcessName()Ljava/lang/String;
    move-result-object v3
    aput-object v3, v1, v2
    invoke-virtual {v4, v1}, Landroid/database/MatrixCursor;->addRow([Ljava/lang/Object;)V
    new-array v1, v0, [Ljava/lang/Object;
    const/4 v2, 0x0
    const-string v3, "réponse"
    aput-object v3, v1, v2
    const/4 v2, 0x1
    const/16 v3, 0x2a
    invoke-static {v3}, Ljava/lang/Integer;->valueOf(I)Ljava/lang/Integer;
    move-result-object v3
    aput-object v3, v1, v2
    invoke-virtual {v4, v1}, Landroid/database/MatrixCursor;->addRow([Ljava/lang/Object;)V
    invoke-virtual {p0}, Lcom/anyandroid/samples/bind/RemoteProvider;->getContext()Landroid/content/Context;
    move-result-object v1
    invoke-virtual {v1}, Landroid/content/Context;->getPackageManager()Landroid/content/pm/PackageManager;
    move-result-object v1
    const-string v2, "android.software.webview"
    invoke-virtual {v1, v2}, Landroid/content/pm/PackageManager;->hasSystemFeature(Ljava/lang/String;)Z
    move-result v1
    if-eqz v1, :sans_webview
    new-array v1, v0, [Ljava/lang/Object;
    const/4 v2, 0x0
    const-string v3, "webview"
    aput-object v3, v1, v2
    const/4 v2, 0x1
    invoke-static {}, Landroid/webkit/WebView;->getCurrentWebViewPackage()Landroid/content/pm/PackageInfo;
    move-result-object v3
    iget-object v3, v3, Landroid/content/pm/PackageInfo;->packageName:Ljava/lang/String;
    aput-object v3, v1, v2
    invoke-virtual {v4, v1}, Landroid/database/MatrixCursor;->addRow([Ljava/lang/Object;)V
    :sans_webview
    return-object v4
.end method

.method public getType(Landroid/net/Uri;)Ljava/lang/String;
    .registers 3
    const/4 v0, 0x0
    return-object v0
.end method

.method public insert(Landroid/net/Uri;Landroid/content/ContentValues;)Landroid/net/Uri;
    .registers 4
    const/4 v0, 0x0
    return-object v0
.end method

.method public delete(Landroid/net/Uri;Ljava/lang/String;[Ljava/lang/String;)I
    .registers 5
    const/4 v0, 0x0
    return v0
.end method

.method public update(Landroid/net/Uri;Landroid/content/ContentValues;Ljava/lang/String;[Ljava/lang/String;)I
    .registers 6
    const/4 v0, 0x0
    return v0
.end method

.method public openFile(Landroid/net/Uri;Ljava/lang/String;)Landroid/os/ParcelFileDescriptor;
    .registers 8
    invoke-virtual {p1}, Landroid/net/Uri;->getLastPathSegment()Ljava/lang/String;
    move-result-object v0
    const-string v1, "tube"
    invoke-virtual {v1, v0}, Ljava/lang/String;->equals(Ljava/lang/Object;)Z
    move-result v1
    if-nez v1, :ends
    const-string v1, "prise"
    invoke-virtual {v1, v0}, Ljava/lang/String;->equals(Ljava/lang/Object;)Z
    move-result v1
    if-eqz v1, :file
    :ends
    invoke-static {}, Landroid/app/Application;->getProcessName()Ljava/lang/String;
    move-result-object v1
    invoke-static {v0, v1}, Lcom/anyandroid/samples/bind/Ends;->written(Ljava/lang/String;Ljava/lang/String;)Landroid/os/ParcelFileDescriptor;
    move-result-object v0
    return-object v0
    :file
    new-instance v0, Ljava/io/File;
    invoke-virtual {p0}, Lcom/anyandroid/samples/bind/RemoteProvider;->getContext()Landroid/content/Context;
    move-result-object v1
    invoke-virtual {v1}, Landroid/content/Context;->getFilesDir()Ljava/io/File;
    move-result-object v1
    const-string v2, "distant.txt"
    invoke-direct {v0, v1, v2}, Ljava/io/File;-><init>(Ljava/io/File;Ljava/lang/String;)V
    new-instance v1, Ljava/lang/StringBuilder;
    invoke-direct {v1}, Ljava/lang/StringBuilder;-><init>()V
    const-string v2, "écrit par "
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-static {}, Landroid/app/Application;->getProcessName()Ljava/lang/String;
    move-result-object v2
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v1
    sget-object v2, Ljava/nio/charset/StandardCharsets;->UTF_8:Ljava/nio/charset/Charset;
    invoke-virtual {v1, v2}, Ljava/lang/String;->getBytes(Ljava/nio/charset/Charset;)[B
    move-result-object v1
    :try_start
    new-instance v2, Ljava/io/FileOutputStream;
    invoke-direct {v2, v0}, Ljava/io/FileOutputStream;-><init>(Ljava/io/File;)V
    invoke-virtual {v2, v1}, Ljava/io/FileOutputStream;->write([B)V
    invoke-virtual {v2}, Ljava/io/FileOutputStream;->close()V
    :try_end
    .catch Ljava/io/IOException; {:try_start .. :try_end} :failed
    const/high16 v1, 0x10000000
    invoke-static {v0, v1}, Landroid/os/ParcelFileDescriptor;->open(Ljava/io/File;I)Landroid/os/ParcelFileDescriptor;
    move-result-object v0
    return-object v0
    :failed
    move-exception v1
    new-instance v2, Ljava/io/FileNotFoundException;
    invoke-virtual {v1}, Ljava/lang/Object;->toString()Ljava/lang/String;
    move-result-object v1
    invoke-direct {v2, v1}, Ljava/io/FileNotFoundException;-><init>(Ljava/lang/String;)V
    throw v2
.end method
