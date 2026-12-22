# Équivalent Java : une chaîne de tâches, chacune planifiée par la précédente.
#
#   public class DemoJobService extends JobService {
#     static long scheduledAt;
#
#     static void schedule(Context c, int id) {
#       JobInfo.Builder b = new JobInfo.Builder(id, new ComponentName(c, DemoJobService.class));
#       JobScheduler s = c.getSystemService(JobScheduler.class);
#       switch (id) {
#         case 1: s.schedule(b.build()); break;                                     // sans contrainte
#         case 2: scheduledAt = SystemClock.elapsedRealtime();
#                 s.schedule(b.setMinimumLatency(500).build()); break;              // délai minimal
#         case 3: s.schedule(b.setRequiredNetworkType(NETWORK_TYPE_ANY).setOverrideDeadline(800).build());
#                 // Prête ou déjà lancée par le planificateur (autre processus) : raison 0 ou -1.
#                 log("tâche 3 retenue par une contrainte " + (s.getPendingJobReason(3) > 0)); break;
#         case 4: JobInfo j = b.build();                                            // deux travaux
#                 s.enqueue(j, new JobWorkItem(new Intent().putExtra("n", "premier")));
#                 s.enqueue(j, new JobWorkItem(new Intent().putExtra("n", "second"))); break;
#         case 5: s.schedule(b.build()); break;                                     // annulée en cours
#       }
#     }
#
#     @Override public boolean onStartJob(JobParameters p) {
#       switch (p.getJobId()) {
#         case 1: log("tâche 1 : onStartJob, rien à faire"); schedule(this, 2); return false;
#         case 2: log("tâche 2 : délai de 500 ms respecté " + (SystemClock.elapsedRealtime() - scheduledAt >= 500));
#                 schedule(this, 3); return false;
#         case 3: log("tâche 3 : échéance dépassée " + p.isOverrideDeadlineExpired()); schedule(this, 4); return false;
#         case 4: JobWorkItem w;
#                 while ((w = p.dequeueWork()) != null) {
#                   log("travail : " + w.getIntent().getStringExtra("n") + ", livraison " + w.getDeliveryCount());
#                   p.completeWork(w);
#                 }
#                 log("tâche 4 : file vide"); schedule(this, 5); return true;
#         default: log("tâche 5 : démarrée, annulée"); getSystemService(JobScheduler.class).cancel(5); return true;
#       }
#     }
#
#     @Override public boolean onStopJob(JobParameters p) {
#       log("tâche " + p.getJobId() + " arrêtée, raison " + p.getStopReason());
#       log("tâches en attente : " + getSystemService(JobScheduler.class).getAllPendingJobs().size());
#       log("fin des tâches");
#       return false;
#     }
#   }

.class public Lcom/anyandroid/samples/jobs/DemoJobService;
.super Landroid/app/job/JobService;
.source "DemoJobService.java"

.field static scheduledAt:J

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/job/JobService;-><init>()V
    return-void
.end method

.method static log(Ljava/lang/String;)V
    .registers 2
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v0, p0}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method

.method static js(Landroid/content/Context;)Landroid/app/job/JobScheduler;
    .registers 2
    const-class v0, Landroid/app/job/JobScheduler;
    invoke-virtual {p0, v0}, Landroid/content/Context;->getSystemService(Ljava/lang/Class;)Ljava/lang/Object;
    move-result-object v0
    check-cast v0, Landroid/app/job/JobScheduler;
    return-object v0
.end method

.method static work(Ljava/lang/String;)Landroid/app/job/JobWorkItem;
    .registers 4
    new-instance v0, Landroid/content/Intent;
    invoke-direct {v0}, Landroid/content/Intent;-><init>()V
    const-string v1, "n"
    invoke-virtual {v0, v1, p0}, Landroid/content/Intent;->putExtra(Ljava/lang/String;Ljava/lang/String;)Landroid/content/Intent;
    new-instance v1, Landroid/app/job/JobWorkItem;
    invoke-direct {v1, v0}, Landroid/app/job/JobWorkItem;-><init>(Landroid/content/Intent;)V
    return-object v1
.end method

.method static schedule(Landroid/content/Context;I)V
    .registers 8
    new-instance v0, Landroid/content/ComponentName;
    const-class v1, Lcom/anyandroid/samples/jobs/DemoJobService;
    invoke-direct {v0, p0, v1}, Landroid/content/ComponentName;-><init>(Landroid/content/Context;Ljava/lang/Class;)V
    new-instance v1, Landroid/app/job/JobInfo$Builder;
    invoke-direct {v1, p1, v0}, Landroid/app/job/JobInfo$Builder;-><init>(ILandroid/content/ComponentName;)V
    invoke-static {p0}, Lcom/anyandroid/samples/jobs/DemoJobService;->js(Landroid/content/Context;)Landroid/app/job/JobScheduler;
    move-result-object v2
    packed-switch p1, :ids
    return-void
    :id1
    invoke-virtual {v1}, Landroid/app/job/JobInfo$Builder;->build()Landroid/app/job/JobInfo;
    move-result-object v3
    invoke-virtual {v2, v3}, Landroid/app/job/JobScheduler;->schedule(Landroid/app/job/JobInfo;)I
    return-void
    :id2
    invoke-static {}, Landroid/os/SystemClock;->elapsedRealtime()J
    move-result-wide v3
    sput-wide v3, Lcom/anyandroid/samples/jobs/DemoJobService;->scheduledAt:J
    const-wide/16 v3, 0x1f4
    invoke-virtual {v1, v3, v4}, Landroid/app/job/JobInfo$Builder;->setMinimumLatency(J)Landroid/app/job/JobInfo$Builder;
    move-result-object v1
    invoke-virtual {v1}, Landroid/app/job/JobInfo$Builder;->build()Landroid/app/job/JobInfo;
    move-result-object v3
    invoke-virtual {v2, v3}, Landroid/app/job/JobScheduler;->schedule(Landroid/app/job/JobInfo;)I
    return-void
    :id3
    const/4 v3, 0x1
    invoke-virtual {v1, v3}, Landroid/app/job/JobInfo$Builder;->setRequiredNetworkType(I)Landroid/app/job/JobInfo$Builder;
    move-result-object v1
    const-wide/16 v3, 0x320
    invoke-virtual {v1, v3, v4}, Landroid/app/job/JobInfo$Builder;->setOverrideDeadline(J)Landroid/app/job/JobInfo$Builder;
    move-result-object v1
    invoke-virtual {v1}, Landroid/app/job/JobInfo$Builder;->build()Landroid/app/job/JobInfo;
    move-result-object v3
    invoke-virtual {v2, v3}, Landroid/app/job/JobScheduler;->schedule(Landroid/app/job/JobInfo;)I
    new-instance v3, Ljava/lang/StringBuilder;
    const-string v4, "t\u00e2che 3 retenue par une contrainte "
    invoke-direct {v3, v4}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    const/4 v4, 0x3
    invoke-virtual {v2, v4}, Landroid/app/job/JobScheduler;->getPendingJobReason(I)I
    move-result v4
    if-gtz v4, :held
    const/4 v4, 0x0
    goto :reason_done
    :held
    const/4 v4, 0x1
    :reason_done
    invoke-virtual {v3, v4}, Ljava/lang/StringBuilder;->append(Z)Ljava/lang/StringBuilder;
    invoke-virtual {v3}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v3
    invoke-static {v3}, Lcom/anyandroid/samples/jobs/DemoJobService;->log(Ljava/lang/String;)V
    return-void
    :id4
    invoke-virtual {v1}, Landroid/app/job/JobInfo$Builder;->build()Landroid/app/job/JobInfo;
    move-result-object v3
    const-string v4, "premier"
    invoke-static {v4}, Lcom/anyandroid/samples/jobs/DemoJobService;->work(Ljava/lang/String;)Landroid/app/job/JobWorkItem;
    move-result-object v4
    invoke-virtual {v2, v3, v4}, Landroid/app/job/JobScheduler;->enqueue(Landroid/app/job/JobInfo;Landroid/app/job/JobWorkItem;)I
    const-string v4, "second"
    invoke-static {v4}, Lcom/anyandroid/samples/jobs/DemoJobService;->work(Ljava/lang/String;)Landroid/app/job/JobWorkItem;
    move-result-object v4
    invoke-virtual {v2, v3, v4}, Landroid/app/job/JobScheduler;->enqueue(Landroid/app/job/JobInfo;Landroid/app/job/JobWorkItem;)I
    return-void
    :id5
    invoke-virtual {v1}, Landroid/app/job/JobInfo$Builder;->build()Landroid/app/job/JobInfo;
    move-result-object v3
    invoke-virtual {v2, v3}, Landroid/app/job/JobScheduler;->schedule(Landroid/app/job/JobInfo;)I
    return-void
    :ids
    .packed-switch 0x1
        :id1
        :id2
        :id3
        :id4
        :id5
    .end packed-switch
.end method

.method public onStartJob(Landroid/app/job/JobParameters;)Z
    .registers 8
    invoke-virtual {p1}, Landroid/app/job/JobParameters;->getJobId()I
    move-result v0
    packed-switch v0, :ids
    # 5 et au-delà : annulée pendant qu'elle tourne
    const-string v1, "t\u00e2che 5 : d\u00e9marr\u00e9e, annul\u00e9e"
    invoke-static {v1}, Lcom/anyandroid/samples/jobs/DemoJobService;->log(Ljava/lang/String;)V
    invoke-static {p0}, Lcom/anyandroid/samples/jobs/DemoJobService;->js(Landroid/content/Context;)Landroid/app/job/JobScheduler;
    move-result-object v1
    const/4 v2, 0x5
    invoke-virtual {v1, v2}, Landroid/app/job/JobScheduler;->cancel(I)V
    const/4 v1, 0x1
    return v1
    :j1
    const-string v1, "t\u00e2che 1 : onStartJob, rien \u00e0 faire"
    invoke-static {v1}, Lcom/anyandroid/samples/jobs/DemoJobService;->log(Ljava/lang/String;)V
    const/4 v1, 0x2
    invoke-static {p0, v1}, Lcom/anyandroid/samples/jobs/DemoJobService;->schedule(Landroid/content/Context;I)V
    const/4 v1, 0x0
    return v1
    :j2
    new-instance v1, Ljava/lang/StringBuilder;
    const-string v2, "t\u00e2che 2 : d\u00e9lai de 500 ms respect\u00e9 "
    invoke-direct {v1, v2}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-static {}, Landroid/os/SystemClock;->elapsedRealtime()J
    move-result-wide v2
    sget-wide v4, Lcom/anyandroid/samples/jobs/DemoJobService;->scheduledAt:J
    sub-long/2addr v2, v4
    const-wide/16 v4, 0x1f4
    cmp-long v2, v2, v4
    if-ltz v2, :early
    const/4 v2, 0x1
    goto :put2
    :early
    const/4 v2, 0x0
    :put2
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Z)Ljava/lang/StringBuilder;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v1
    invoke-static {v1}, Lcom/anyandroid/samples/jobs/DemoJobService;->log(Ljava/lang/String;)V
    const/4 v1, 0x3
    invoke-static {p0, v1}, Lcom/anyandroid/samples/jobs/DemoJobService;->schedule(Landroid/content/Context;I)V
    const/4 v1, 0x0
    return v1
    :j3
    new-instance v1, Ljava/lang/StringBuilder;
    const-string v2, "t\u00e2che 3 : \u00e9ch\u00e9ance d\u00e9pass\u00e9e "
    invoke-direct {v1, v2}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-virtual {p1}, Landroid/app/job/JobParameters;->isOverrideDeadlineExpired()Z
    move-result v2
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Z)Ljava/lang/StringBuilder;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v1
    invoke-static {v1}, Lcom/anyandroid/samples/jobs/DemoJobService;->log(Ljava/lang/String;)V
    const/4 v1, 0x4
    invoke-static {p0, v1}, Lcom/anyandroid/samples/jobs/DemoJobService;->schedule(Landroid/content/Context;I)V
    const/4 v1, 0x0
    return v1
    :j4
    :loop
    invoke-virtual {p1}, Landroid/app/job/JobParameters;->dequeueWork()Landroid/app/job/JobWorkItem;
    move-result-object v1
    if-eqz v1, :empty
    new-instance v2, Ljava/lang/StringBuilder;
    const-string v3, "travail : "
    invoke-direct {v2, v3}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-virtual {v1}, Landroid/app/job/JobWorkItem;->getIntent()Landroid/content/Intent;
    move-result-object v3
    const-string v4, "n"
    invoke-virtual {v3, v4}, Landroid/content/Intent;->getStringExtra(Ljava/lang/String;)Ljava/lang/String;
    move-result-object v3
    invoke-virtual {v2, v3}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const-string v3, ", livraison "
    invoke-virtual {v2, v3}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v1}, Landroid/app/job/JobWorkItem;->getDeliveryCount()I
    move-result v3
    invoke-virtual {v2, v3}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    invoke-virtual {v2}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v2
    invoke-static {v2}, Lcom/anyandroid/samples/jobs/DemoJobService;->log(Ljava/lang/String;)V
    invoke-virtual {p1, v1}, Landroid/app/job/JobParameters;->completeWork(Landroid/app/job/JobWorkItem;)V
    goto :loop
    :empty
    const-string v1, "t\u00e2che 4 : file vide"
    invoke-static {v1}, Lcom/anyandroid/samples/jobs/DemoJobService;->log(Ljava/lang/String;)V
    const/4 v1, 0x5
    invoke-static {p0, v1}, Lcom/anyandroid/samples/jobs/DemoJobService;->schedule(Landroid/content/Context;I)V
    const/4 v1, 0x1
    return v1
    :ids
    .packed-switch 0x1
        :j1
        :j2
        :j3
        :j4
    .end packed-switch
.end method

.method public onStopJob(Landroid/app/job/JobParameters;)Z
    .registers 5
    new-instance v0, Ljava/lang/StringBuilder;
    const-string v1, "t\u00e2che "
    invoke-direct {v0, v1}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-virtual {p1}, Landroid/app/job/JobParameters;->getJobId()I
    move-result v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v1, " arr\u00eat\u00e9e, raison "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {p1}, Landroid/app/job/JobParameters;->getStopReason()I
    move-result v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-static {v0}, Lcom/anyandroid/samples/jobs/DemoJobService;->log(Ljava/lang/String;)V
    new-instance v0, Ljava/lang/StringBuilder;
    const-string v1, "t\u00e2ches en attente : "
    invoke-direct {v0, v1}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-static {p0}, Lcom/anyandroid/samples/jobs/DemoJobService;->js(Landroid/content/Context;)Landroid/app/job/JobScheduler;
    move-result-object v1
    invoke-virtual {v1}, Landroid/app/job/JobScheduler;->getAllPendingJobs()Ljava/util/List;
    move-result-object v1
    invoke-interface {v1}, Ljava/util/List;->size()I
    move-result v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-static {v0}, Lcom/anyandroid/samples/jobs/DemoJobService;->log(Ljava/lang/String;)V
    const-string v0, "fin des t\u00e2ches"
    invoke-static {v0}, Lcom/anyandroid/samples/jobs/DemoJobService;->log(Ljava/lang/String;)V
    const/4 v0, 0x0
    return v0
.end method
