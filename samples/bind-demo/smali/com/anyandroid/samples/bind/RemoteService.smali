# Équivalent Java :
#
#   // Déclaré dans un autre processus (android:process=":remote").
#   public class RemoteService extends Service {
#     private final PingReceiver ping = new PingReceiver();
#     @Override public void onCreate() {
#       registerReceiver(ping, new IntentFilter("com.anyandroid.samples.bind.PING"), RECEIVER_NOT_EXPORTED);
#       new Handler(Looper.getMainLooper()).post(new RemoteWindow(this));  // une fenêtre de « :remote »
#     }
#     @Override public void onDestroy() { unregisterReceiver(ping); }
#     @Override public IBinder onBind(Intent intent) { return new WaitBinder(); }
#   }
.class public Lcom/anyandroid/samples/bind/RemoteService;
.super Landroid/app/Service;
.source "RemoteService.java"

.field private final ping:Lcom/anyandroid/samples/bind/PingReceiver;

.method public constructor <init>()V
    .registers 2
    invoke-direct {p0}, Landroid/app/Service;-><init>()V
    new-instance v0, Lcom/anyandroid/samples/bind/PingReceiver;
    invoke-direct {v0}, Lcom/anyandroid/samples/bind/PingReceiver;-><init>()V
    iput-object v0, p0, Lcom/anyandroid/samples/bind/RemoteService;->ping:Lcom/anyandroid/samples/bind/PingReceiver;
    return-void
.end method

.method public onCreate()V
    .registers 5
    invoke-super {p0}, Landroid/app/Service;->onCreate()V
    new-instance v0, Landroid/content/IntentFilter;
    const-string v1, "com.anyandroid.samples.bind.PING"
    invoke-direct {v0, v1}, Landroid/content/IntentFilter;-><init>(Ljava/lang/String;)V
    iget-object v1, p0, Lcom/anyandroid/samples/bind/RemoteService;->ping:Lcom/anyandroid/samples/bind/PingReceiver;
    const/4 v2, 0x4
    invoke-virtual {p0, v1, v0, v2}, Lcom/anyandroid/samples/bind/RemoteService;->registerReceiver(Landroid/content/BroadcastReceiver;Landroid/content/IntentFilter;I)Landroid/content/Intent;
    new-instance v0, Landroid/os/Handler;
    invoke-static {}, Landroid/os/Looper;->getMainLooper()Landroid/os/Looper;
    move-result-object v1
    invoke-direct {v0, v1}, Landroid/os/Handler;-><init>(Landroid/os/Looper;)V
    new-instance v1, Lcom/anyandroid/samples/bind/RemoteWindow;
    invoke-direct {v1, p0}, Lcom/anyandroid/samples/bind/RemoteWindow;-><init>(Landroid/content/Context;)V
    invoke-virtual {v0, v1}, Landroid/os/Handler;->post(Ljava/lang/Runnable;)Z
    return-void
.end method

.method public onDestroy()V
    .registers 2
    iget-object v0, p0, Lcom/anyandroid/samples/bind/RemoteService;->ping:Lcom/anyandroid/samples/bind/PingReceiver;
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/bind/RemoteService;->unregisterReceiver(Landroid/content/BroadcastReceiver;)V
    invoke-super {p0}, Landroid/app/Service;->onDestroy()V
    return-void
.end method

.method public onBind(Landroid/content/Intent;)Landroid/os/IBinder;
    .registers 3
    new-instance v0, Lcom/anyandroid/samples/bind/WaitBinder;
    invoke-direct {v0}, Lcom/anyandroid/samples/bind/WaitBinder;-><init>()V
    return-object v0
.end method
