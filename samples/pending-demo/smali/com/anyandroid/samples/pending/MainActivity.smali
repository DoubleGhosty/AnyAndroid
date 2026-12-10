# Équivalent Java :
#
#   public class MainActivity extends Activity {
#     static final int IMMUTABLE = PendingIntent.FLAG_IMMUTABLE;
#     int step;
#
#     Intent second(int n) { return new Intent(this, SecondActivity.class).putExtra("n", n); }
#
#     @Override protected void onResume() {
#       super.onResume();
#       try {
#         switch (++step) {
#           case 1: PendingIntent.getActivity(this, 1, second(1), IMMUTABLE).send(); break;
#           case 2: PendingIntent.getActivities(this, 2,
#                       new Intent[] {new Intent(this, ThirdActivity.class), second(2)}, IMMUTABLE).send(); break;
#           case 3: startIntentSenderForResult(
#                       PendingIntent.getActivity(this, 3, second(3), IMMUTABLE).getIntentSender(),
#                       99, null, 0, 0, 0); break;
#           case 4: getSystemService(AlarmManager.class).set(AlarmManager.ELAPSED_REALTIME,
#                       SystemClock.elapsedRealtime() + 100,
#                       PendingIntent.getActivity(this, 4, second(4), IMMUTABLE)); break;
#           default: System.out.println("fin des intentions différées");
#         }
#       } catch (Exception e) {
#         System.out.println("échec : " + e);
#       }
#     }
#
#     @Override protected void onActivityResult(int requestCode, int resultCode, Intent data) {
#       super.onActivityResult(requestCode, resultCode, data);
#       System.out.println("résultat " + requestCode + " : code " + resultCode + ", réponse "
#           + data.getStringExtra("réponse"));
#     }
#   }

.class public Lcom/anyandroid/samples/pending/MainActivity;
.super Landroid/app/Activity;
.source "MainActivity.java"

.field step:I

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method second(I)Landroid/content/Intent;
    .registers 5
    new-instance v0, Landroid/content/Intent;
    const-class v1, Lcom/anyandroid/samples/pending/SecondActivity;
    invoke-direct {v0, p0, v1}, Landroid/content/Intent;-><init>(Landroid/content/Context;Ljava/lang/Class;)V
    const-string v1, "n"
    invoke-virtual {v0, v1, p1}, Landroid/content/Intent;->putExtra(Ljava/lang/String;I)Landroid/content/Intent;
    return-object v0
.end method

.method protected onResume()V
    .registers 12
    invoke-super {p0}, Landroid/app/Activity;->onResume()V
    iget v0, p0, Lcom/anyandroid/samples/pending/MainActivity;->step:I
    add-int/lit8 v0, v0, 0x1
    iput v0, p0, Lcom/anyandroid/samples/pending/MainActivity;->step:I
    const/high16 v9, 0x4000000
    :try_start
    const/4 v1, 0x1
    if-ne v0, v1, :s2
    invoke-virtual {p0, v1}, Lcom/anyandroid/samples/pending/MainActivity;->second(I)Landroid/content/Intent;
    move-result-object v2
    invoke-static {p0, v1, v2, v9}, Landroid/app/PendingIntent;->getActivity(Landroid/content/Context;ILandroid/content/Intent;I)Landroid/app/PendingIntent;
    move-result-object v2
    invoke-virtual {v2}, Landroid/app/PendingIntent;->send()V
    goto :done
    :s2
    const/4 v1, 0x2
    if-ne v0, v1, :s3
    const/4 v3, 0x2
    new-array v2, v3, [Landroid/content/Intent;
    new-instance v3, Landroid/content/Intent;
    const-class v4, Lcom/anyandroid/samples/pending/ThirdActivity;
    invoke-direct {v3, p0, v4}, Landroid/content/Intent;-><init>(Landroid/content/Context;Ljava/lang/Class;)V
    const/4 v4, 0x0
    aput-object v3, v2, v4
    invoke-virtual {p0, v1}, Lcom/anyandroid/samples/pending/MainActivity;->second(I)Landroid/content/Intent;
    move-result-object v3
    const/4 v4, 0x1
    aput-object v3, v2, v4
    invoke-static {p0, v1, v2, v9}, Landroid/app/PendingIntent;->getActivities(Landroid/content/Context;I[Landroid/content/Intent;I)Landroid/app/PendingIntent;
    move-result-object v2
    invoke-virtual {v2}, Landroid/app/PendingIntent;->send()V
    goto :done
    :s3
    const/4 v1, 0x3
    if-ne v0, v1, :s4
    invoke-virtual {p0, v1}, Lcom/anyandroid/samples/pending/MainActivity;->second(I)Landroid/content/Intent;
    move-result-object v2
    invoke-static {p0, v1, v2, v9}, Landroid/app/PendingIntent;->getActivity(Landroid/content/Context;ILandroid/content/Intent;I)Landroid/app/PendingIntent;
    move-result-object v2
    invoke-virtual {v2}, Landroid/app/PendingIntent;->getIntentSender()Landroid/content/IntentSender;
    move-result-object v4
    const/16 v5, 0x63
    const/4 v6, 0x0
    const/4 v7, 0x0
    const/4 v8, 0x0
    const/4 v9, 0x0
    move-object v3, p0
    invoke-virtual/range {v3 .. v9}, Lcom/anyandroid/samples/pending/MainActivity;->startIntentSenderForResult(Landroid/content/IntentSender;ILandroid/content/Intent;III)V
    goto :done
    :s4
    const/4 v1, 0x4
    if-ne v0, v1, :s5
    const-class v2, Landroid/app/AlarmManager;
    invoke-virtual {p0, v2}, Lcom/anyandroid/samples/pending/MainActivity;->getSystemService(Ljava/lang/Class;)Ljava/lang/Object;
    move-result-object v2
    check-cast v2, Landroid/app/AlarmManager;
    invoke-static {}, Landroid/os/SystemClock;->elapsedRealtime()J
    move-result-wide v4
    const-wide/16 v6, 0x64
    add-long/2addr v4, v6
    invoke-virtual {p0, v1}, Lcom/anyandroid/samples/pending/MainActivity;->second(I)Landroid/content/Intent;
    move-result-object v6
    invoke-static {p0, v1, v6, v9}, Landroid/app/PendingIntent;->getActivity(Landroid/content/Context;ILandroid/content/Intent;I)Landroid/app/PendingIntent;
    move-result-object v6
    const/4 v3, 0x3
    invoke-virtual {v2, v3, v4, v5, v6}, Landroid/app/AlarmManager;->set(IJLandroid/app/PendingIntent;)V
    goto :done
    :s5
    sget-object v1, Ljava/lang/System;->out:Ljava/io/PrintStream;
    const-string v2, "fin des intentions différées"
    invoke-virtual {v1, v2}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    :try_end
    .catch Ljava/lang/Exception; {:try_start .. :try_end} :failed
    :done
    return-void
    :failed
    move-exception v1
    new-instance v2, Ljava/lang/StringBuilder;
    invoke-direct {v2}, Ljava/lang/StringBuilder;-><init>()V
    const-string v3, "échec : "
    invoke-virtual {v2, v3}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v2, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/Object;)Ljava/lang/StringBuilder;
    sget-object v1, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v2}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v2
    invoke-virtual {v1, v2}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method

.method protected onActivityResult(IILandroid/content/Intent;)V
    .registers 8
    invoke-super {p0, p1, p2, p3}, Landroid/app/Activity;->onActivityResult(IILandroid/content/Intent;)V
    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    const-string v1, "résultat "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0, p1}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v1, " : code "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0, p2}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v1, ", réponse "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const-string v1, "réponse"
    invoke-virtual {p3, v1}, Landroid/content/Intent;->getStringExtra(Ljava/lang/String;)Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    sget-object v1, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v2
    invoke-virtual {v1, v2}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method
