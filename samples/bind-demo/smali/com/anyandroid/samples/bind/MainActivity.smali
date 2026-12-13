# Équivalent Java :
#
#   public class MainActivity extends Activity {
#     static final String ECHO = "com.anyandroid.samples.bind.ECHO";
#     Conn first;
#     Conn second;
#
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       TextView text = new TextView(this);
#       text.setText("Services liés");
#       setContentView(text);
#       first = new Conn("A", this);
#       // Intention implicite limitée au paquet, comme le demande validateServiceIntent.
#       boolean ok = bindService(new Intent(ECHO).setPackage(getPackageName()), first, BIND_AUTO_CREATE);
#       System.out.println("bindService A : " + ok);
#     }
#
#     void connected(Conn c) {
#       if (c == first) {
#         // Même intention : le Binder déjà publié, sans second onBind.
#         second = new Conn("B", this);
#         boolean ok = bindService(new Intent(ECHO).setPackage(getPackageName()), second, BIND_AUTO_CREATE);
#         System.out.println("bindService B : " + ok);
#       } else {
#         unbindService(first);
#         System.out.println("unbindService A");
#         unbindService(second);
#         System.out.println("unbindService B");
#         // Puis le service d'un autre processus, appelé depuis le fil principal.
#         bindService(new Intent("com.anyandroid.samples.bind.REMOTE").setPackage(getPackageName()),
#             new RemoteConn(this), BIND_AUTO_CREATE);
#       }
#     }
#   }

.class public Lcom/anyandroid/samples/bind/MainActivity;
.super Landroid/app/Activity;
.source "MainActivity.java"

.field first:Lcom/anyandroid/samples/bind/Conn;
.field second:Lcom/anyandroid/samples/bind/Conn;

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method private bindEcho(Lcom/anyandroid/samples/bind/Conn;Ljava/lang/String;)V
    .registers 7
    new-instance v0, Landroid/content/Intent;
    const-string v1, "com.anyandroid.samples.bind.ECHO"
    invoke-direct {v0, v1}, Landroid/content/Intent;-><init>(Ljava/lang/String;)V
    invoke-virtual {p0}, Lcom/anyandroid/samples/bind/MainActivity;->getPackageName()Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Landroid/content/Intent;->setPackage(Ljava/lang/String;)Landroid/content/Intent;
    const/4 v1, 0x1
    invoke-virtual {p0, v0, p1, v1}, Lcom/anyandroid/samples/bind/MainActivity;->bindService(Landroid/content/Intent;Landroid/content/ServiceConnection;I)Z
    move-result v1
    new-instance v2, Ljava/lang/StringBuilder;
    invoke-direct {v2}, Ljava/lang/StringBuilder;-><init>()V
    const-string v3, "bindService "
    invoke-virtual {v2, v3}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v2, p2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const-string v3, " : "
    invoke-virtual {v2, v3}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v2, v1}, Ljava/lang/StringBuilder;->append(Z)Ljava/lang/StringBuilder;
    sget-object v3, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v2}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v2
    invoke-virtual {v3, v2}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 5
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    new-instance v0, Landroid/widget/TextView;
    invoke-direct {v0, p0}, Landroid/widget/TextView;-><init>(Landroid/content/Context;)V
    const-string v1, "Services liés"
    invoke-virtual {v0, v1}, Landroid/widget/TextView;->setText(Ljava/lang/CharSequence;)V
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/bind/MainActivity;->setContentView(Landroid/view/View;)V
    new-instance v0, Lcom/anyandroid/samples/bind/Conn;
    const-string v1, "A"
    invoke-direct {v0, v1, p0}, Lcom/anyandroid/samples/bind/Conn;-><init>(Ljava/lang/String;Lcom/anyandroid/samples/bind/MainActivity;)V
    iput-object v0, p0, Lcom/anyandroid/samples/bind/MainActivity;->first:Lcom/anyandroid/samples/bind/Conn;
    invoke-direct {p0, v0, v1}, Lcom/anyandroid/samples/bind/MainActivity;->bindEcho(Lcom/anyandroid/samples/bind/Conn;Ljava/lang/String;)V
    return-void
.end method

.method connected(Lcom/anyandroid/samples/bind/Conn;)V
    .registers 5
    iget-object v0, p0, Lcom/anyandroid/samples/bind/MainActivity;->first:Lcom/anyandroid/samples/bind/Conn;
    sget-object v2, Ljava/lang/System;->out:Ljava/io/PrintStream;
    if-ne p1, v0, :second
    new-instance v0, Lcom/anyandroid/samples/bind/Conn;
    const-string v1, "B"
    invoke-direct {v0, v1, p0}, Lcom/anyandroid/samples/bind/Conn;-><init>(Ljava/lang/String;Lcom/anyandroid/samples/bind/MainActivity;)V
    iput-object v0, p0, Lcom/anyandroid/samples/bind/MainActivity;->second:Lcom/anyandroid/samples/bind/Conn;
    invoke-direct {p0, v0, v1}, Lcom/anyandroid/samples/bind/MainActivity;->bindEcho(Lcom/anyandroid/samples/bind/Conn;Ljava/lang/String;)V
    return-void
    :second
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/bind/MainActivity;->unbindService(Landroid/content/ServiceConnection;)V
    const-string v1, "unbindService A"
    invoke-virtual {v2, v1}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    iget-object v0, p0, Lcom/anyandroid/samples/bind/MainActivity;->second:Lcom/anyandroid/samples/bind/Conn;
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/bind/MainActivity;->unbindService(Landroid/content/ServiceConnection;)V
    const-string v1, "unbindService B"
    invoke-virtual {v2, v1}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    new-instance v0, Landroid/content/Intent;
    const-string v1, "com.anyandroid.samples.bind.REMOTE"
    invoke-direct {v0, v1}, Landroid/content/Intent;-><init>(Ljava/lang/String;)V
    invoke-virtual {p0}, Lcom/anyandroid/samples/bind/MainActivity;->getPackageName()Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Landroid/content/Intent;->setPackage(Ljava/lang/String;)Landroid/content/Intent;
    new-instance v1, Lcom/anyandroid/samples/bind/RemoteConn;
    invoke-direct {v1, p0}, Lcom/anyandroid/samples/bind/RemoteConn;-><init>(Lcom/anyandroid/samples/bind/MainActivity;)V
    const/4 v2, 0x1
    invoke-virtual {p0, v0, v1, v2}, Lcom/anyandroid/samples/bind/MainActivity;->bindService(Landroid/content/Intent;Landroid/content/ServiceConnection;I)Z
    return-void
.end method
