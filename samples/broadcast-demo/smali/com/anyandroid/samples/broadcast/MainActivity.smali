# Équivalent Java :
#
#   public class MainActivity extends Activity {
#     static final String PING = "com.anyandroid.samples.broadcast.PING";
#     static final String ORDER = "com.anyandroid.samples.broadcast.ORDER";
#     static final String PENDING = "com.anyandroid.samples.broadcast.PENDING";
#
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       TextView text = new TextView(this);
#       text.setText("Diffusions");
#       setContentView(text);
#       IntentFilter filter = new IntentFilter(PING);
#       filter.addAction(ORDER);
#       filter.addAction(PENDING);
#       filter.setPriority(10);
#       registerReceiver(new Receiver("dynamique"), filter, Context.RECEIVER_NOT_EXPORTED);
#       sendBroadcast(new Intent(PING).setPackage(getPackageName()));  // les deux récepteurs
#       sendBroadcast(new Intent(PING));  // implicite : pas le récepteur du manifeste
#       sendOrderedBroadcast(new Intent(ORDER).setPackage(getPackageName()), null,
#           new Receiver("résultat"), null, 0, "début", null);
#       // Une intention différée de diffusion, comme celles qu'AlarmManager envoie.
#       PendingIntent.getBroadcast(this, 0, new Intent(PENDING).setPackage(getPackageName()),
#           PendingIntent.FLAG_IMMUTABLE).send();
#     }
#   }

.class public Lcom/anyandroid/samples/broadcast/MainActivity;
.super Landroid/app/Activity;
.source "MainActivity.java"

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 11
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V

    new-instance v0, Landroid/widget/TextView;
    invoke-direct {v0, p0}, Landroid/widget/TextView;-><init>(Landroid/content/Context;)V
    const-string v1, "Diffusions"
    invoke-virtual {v0, v1}, Landroid/widget/TextView;->setText(Ljava/lang/CharSequence;)V
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/broadcast/MainActivity;->setContentView(Landroid/view/View;)V

    new-instance v0, Landroid/content/IntentFilter;
    const-string v1, "com.anyandroid.samples.broadcast.PING"
    invoke-direct {v0, v1}, Landroid/content/IntentFilter;-><init>(Ljava/lang/String;)V
    const-string v1, "com.anyandroid.samples.broadcast.ORDER"
    invoke-virtual {v0, v1}, Landroid/content/IntentFilter;->addAction(Ljava/lang/String;)V
    const-string v1, "com.anyandroid.samples.broadcast.PENDING"
    invoke-virtual {v0, v1}, Landroid/content/IntentFilter;->addAction(Ljava/lang/String;)V
    const/16 v1, 0xa
    invoke-virtual {v0, v1}, Landroid/content/IntentFilter;->setPriority(I)V
    new-instance v1, Lcom/anyandroid/samples/broadcast/Receiver;
    const-string v2, "dynamique"
    invoke-direct {v1, v2}, Lcom/anyandroid/samples/broadcast/Receiver;-><init>(Ljava/lang/String;)V
    const/4 v2, 0x4
    invoke-virtual {p0, v1, v0, v2}, Lcom/anyandroid/samples/broadcast/MainActivity;->registerReceiver(Landroid/content/BroadcastReceiver;Landroid/content/IntentFilter;I)Landroid/content/Intent;

    invoke-virtual {p0}, Lcom/anyandroid/samples/broadcast/MainActivity;->getPackageName()Ljava/lang/String;
    move-result-object v3

    new-instance v0, Landroid/content/Intent;
    const-string v1, "com.anyandroid.samples.broadcast.PING"
    invoke-direct {v0, v1}, Landroid/content/Intent;-><init>(Ljava/lang/String;)V
    invoke-virtual {v0, v3}, Landroid/content/Intent;->setPackage(Ljava/lang/String;)Landroid/content/Intent;
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/broadcast/MainActivity;->sendBroadcast(Landroid/content/Intent;)V

    new-instance v0, Landroid/content/Intent;
    invoke-direct {v0, v1}, Landroid/content/Intent;-><init>(Ljava/lang/String;)V
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/broadcast/MainActivity;->sendBroadcast(Landroid/content/Intent;)V

    new-instance v2, Landroid/content/Intent;
    const-string v1, "com.anyandroid.samples.broadcast.ORDER"
    invoke-direct {v2, v1}, Landroid/content/Intent;-><init>(Ljava/lang/String;)V
    invoke-virtual {v2, v3}, Landroid/content/Intent;->setPackage(Ljava/lang/String;)Landroid/content/Intent;
    const/4 v3, 0x0
    new-instance v4, Lcom/anyandroid/samples/broadcast/Receiver;
    const-string v1, "résultat"
    invoke-direct {v4, v1}, Lcom/anyandroid/samples/broadcast/Receiver;-><init>(Ljava/lang/String;)V
    const/4 v5, 0x0
    const/4 v6, 0x0
    const-string v7, "début"
    const/4 v8, 0x0
    move-object v1, p0
    invoke-virtual/range {v1 .. v8}, Lcom/anyandroid/samples/broadcast/MainActivity;->sendOrderedBroadcast(Landroid/content/Intent;Ljava/lang/String;Landroid/content/BroadcastReceiver;Landroid/os/Handler;ILjava/lang/String;Landroid/os/Bundle;)V

    invoke-virtual {p0}, Lcom/anyandroid/samples/broadcast/MainActivity;->getPackageName()Ljava/lang/String;
    move-result-object v3
    new-instance v0, Landroid/content/Intent;
    const-string v1, "com.anyandroid.samples.broadcast.PENDING"
    invoke-direct {v0, v1}, Landroid/content/Intent;-><init>(Ljava/lang/String;)V
    invoke-virtual {v0, v3}, Landroid/content/Intent;->setPackage(Ljava/lang/String;)Landroid/content/Intent;
    const/4 v1, 0x0
    const/high16 v2, 0x4000000
    invoke-static {p0, v1, v0, v2}, Landroid/app/PendingIntent;->getBroadcast(Landroid/content/Context;ILandroid/content/Intent;I)Landroid/app/PendingIntent;
    move-result-object v0
    invoke-virtual {v0}, Landroid/app/PendingIntent;->send()V
    return-void
.end method
