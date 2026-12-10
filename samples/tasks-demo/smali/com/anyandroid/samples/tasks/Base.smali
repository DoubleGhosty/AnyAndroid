# Équivalent Java : une chaîne de lancements entre tâches, chaque étape lancée par la précédente.
#
#   public class Base extends Activity {
#     boolean started;
#
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       TextView text = new TextView(this);
#       text.setText(getClass().getSimpleName());
#       setContentView(text);
#       System.out.println(getClass().getSimpleName() + " créée : tâche " + getTaskId()
#           + (isTaskRoot() ? ", racine" : ""));
#     }
#
#     @Override protected void onResume() {
#       super.onResume();
#       if (!started) {
#         started = true;
#         step(getIntent().getIntExtra("n", 0));
#       } else {
#         System.out.println(getClass().getSimpleName() + " revient : tâche " + getTaskId());
#         if (this instanceof SoloActivity) {
#           finish();                         // sa tâche se vide : la tâche suivante revient
#         } else {
#           tasks();
#           System.out.println("fin des tâches");
#         }
#       }
#     }
#
#     void go(Class<?> c, int n, int flags) {
#       startActivity(new Intent(this, c).putExtra("n", n).addFlags(flags));
#     }
#
#     // « tâches : 3 .SoloActivity (1), 2 .NextActivity (2) » : getRunningTasks, de devant à derrière.
#     void tasks() {
#       StringBuilder s = new StringBuilder("tâches :");
#       for (ActivityManager.RunningTaskInfo t : getSystemService(ActivityManager.class).getRunningTasks(10)) {
#         s.append(' ').append(t.taskId).append(' ').append(t.topActivity.getShortClassName())
#             .append(" (").append(t.numActivities).append(')');
#       }
#       System.out.println(s);
#     }
#
#     void step(int n) {
#       switch (n) {
#         case 0: go(OtherActivity.class, 1, NEW_TASK); break;  // autre affinité : nouvelle tâche
#         case 1: tasks(); go(NextActivity.class, 2, 0); break; // dans la tâche de OtherActivity
#         case 2: go(SoloActivity.class, 3, 0); break;          // singleInstance : sa propre tâche
#         case 3: tasks(); go(NextActivity.class, 4, 0); break; // depuis singleInstance : tâche de Main
#         case 4: tasks(); moveTaskToBack(true); break;         // la tâche de Main passe derrière
#       }
#     }
#   }

.class public Lcom/anyandroid/samples/tasks/Base;
.super Landroid/app/Activity;
.source "Base.java"

.field started:Z

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method static log(Ljava/lang/String;)V
    .registers 2
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v0, p0}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method

.method name()Ljava/lang/String;
    .registers 2
    invoke-virtual {p0}, Ljava/lang/Object;->getClass()Ljava/lang/Class;
    move-result-object v0
    invoke-virtual {v0}, Ljava/lang/Class;->getSimpleName()Ljava/lang/String;
    move-result-object v0
    return-object v0
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 5
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    new-instance v0, Landroid/widget/TextView;
    invoke-direct {v0, p0}, Landroid/widget/TextView;-><init>(Landroid/content/Context;)V
    invoke-virtual {p0}, Lcom/anyandroid/samples/tasks/Base;->name()Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Landroid/widget/TextView;->setText(Ljava/lang/CharSequence;)V
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/tasks/Base;->setContentView(Landroid/view/View;)V
    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const-string v1, " cr\u00e9\u00e9e : t\u00e2che "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {p0}, Lcom/anyandroid/samples/tasks/Base;->getTaskId()I
    move-result v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    invoke-virtual {p0}, Lcom/anyandroid/samples/tasks/Base;->isTaskRoot()Z
    move-result v1
    if-eqz v1, :print
    const-string v1, ", racine"
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    :print
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-static {v0}, Lcom/anyandroid/samples/tasks/Base;->log(Ljava/lang/String;)V
    return-void
.end method

.method protected onResume()V
    .registers 5
    invoke-super {p0}, Landroid/app/Activity;->onResume()V
    iget-boolean v0, p0, Lcom/anyandroid/samples/tasks/Base;->started:Z
    if-nez v0, :again
    const/4 v0, 0x1
    iput-boolean v0, p0, Lcom/anyandroid/samples/tasks/Base;->started:Z
    invoke-virtual {p0}, Lcom/anyandroid/samples/tasks/Base;->getIntent()Landroid/content/Intent;
    move-result-object v0
    const-string v1, "n"
    const/4 v2, 0x0
    invoke-virtual {v0, v1, v2}, Landroid/content/Intent;->getIntExtra(Ljava/lang/String;I)I
    move-result v0
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/tasks/Base;->step(I)V
    return-void
    :again
    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    invoke-virtual {p0}, Lcom/anyandroid/samples/tasks/Base;->name()Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const-string v1, " revient : t\u00e2che "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {p0}, Lcom/anyandroid/samples/tasks/Base;->getTaskId()I
    move-result v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-static {v0}, Lcom/anyandroid/samples/tasks/Base;->log(Ljava/lang/String;)V
    instance-of v0, p0, Lcom/anyandroid/samples/tasks/SoloActivity;
    if-eqz v0, :last
    invoke-virtual {p0}, Lcom/anyandroid/samples/tasks/Base;->finish()V
    return-void
    :last
    invoke-virtual {p0}, Lcom/anyandroid/samples/tasks/Base;->tasks()V
    const-string v0, "fin des t\u00e2ches"
    invoke-static {v0}, Lcom/anyandroid/samples/tasks/Base;->log(Ljava/lang/String;)V
    return-void
.end method

.method go(Ljava/lang/Class;II)V
    .registers 7
    new-instance v0, Landroid/content/Intent;
    invoke-direct {v0, p0, p1}, Landroid/content/Intent;-><init>(Landroid/content/Context;Ljava/lang/Class;)V
    const-string v1, "n"
    invoke-virtual {v0, v1, p2}, Landroid/content/Intent;->putExtra(Ljava/lang/String;I)Landroid/content/Intent;
    invoke-virtual {v0, p3}, Landroid/content/Intent;->addFlags(I)Landroid/content/Intent;
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/tasks/Base;->startActivity(Landroid/content/Intent;)V
    return-void
.end method

.method tasks()V
    .registers 7
    new-instance v0, Ljava/lang/StringBuilder;
    const-string v1, "t\u00e2ches :"
    invoke-direct {v0, v1}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    const-class v1, Landroid/app/ActivityManager;
    invoke-virtual {p0, v1}, Lcom/anyandroid/samples/tasks/Base;->getSystemService(Ljava/lang/Class;)Ljava/lang/Object;
    move-result-object v1
    check-cast v1, Landroid/app/ActivityManager;
    const/16 v2, 0xa
    invoke-virtual {v1, v2}, Landroid/app/ActivityManager;->getRunningTasks(I)Ljava/util/List;
    move-result-object v1
    invoke-interface {v1}, Ljava/util/List;->iterator()Ljava/util/Iterator;
    move-result-object v1
    :loop
    invoke-interface {v1}, Ljava/util/Iterator;->hasNext()Z
    move-result v2
    if-eqz v2, :done
    invoke-interface {v1}, Ljava/util/Iterator;->next()Ljava/lang/Object;
    move-result-object v2
    check-cast v2, Landroid/app/ActivityManager$RunningTaskInfo;
    const/16 v3, 0x20
    invoke-virtual {v0, v3}, Ljava/lang/StringBuilder;->append(C)Ljava/lang/StringBuilder;
    iget v4, v2, Landroid/app/ActivityManager$RunningTaskInfo;->taskId:I
    invoke-virtual {v0, v4}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    invoke-virtual {v0, v3}, Ljava/lang/StringBuilder;->append(C)Ljava/lang/StringBuilder;
    iget-object v4, v2, Landroid/app/ActivityManager$RunningTaskInfo;->topActivity:Landroid/content/ComponentName;
    invoke-virtual {v4}, Landroid/content/ComponentName;->getShortClassName()Ljava/lang/String;
    move-result-object v4
    invoke-virtual {v0, v4}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const-string v4, " ("
    invoke-virtual {v0, v4}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    iget v4, v2, Landroid/app/ActivityManager$RunningTaskInfo;->numActivities:I
    invoke-virtual {v0, v4}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const/16 v4, 0x29
    invoke-virtual {v0, v4}, Ljava/lang/StringBuilder;->append(C)Ljava/lang/StringBuilder;
    goto :loop
    :done
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-static {v0}, Lcom/anyandroid/samples/tasks/Base;->log(Ljava/lang/String;)V
    return-void
.end method

.method step(I)V
    .registers 5
    const/4 v2, 0x0
    packed-switch p1, :steps
    return-void
    :s0
    const-class v0, Lcom/anyandroid/samples/tasks/OtherActivity;
    const/4 v1, 0x1
    const/high16 v2, 0x10000000
    invoke-virtual {p0, v0, v1, v2}, Lcom/anyandroid/samples/tasks/Base;->go(Ljava/lang/Class;II)V
    return-void
    :s1
    invoke-virtual {p0}, Lcom/anyandroid/samples/tasks/Base;->tasks()V
    const-class v0, Lcom/anyandroid/samples/tasks/NextActivity;
    const/4 v1, 0x2
    invoke-virtual {p0, v0, v1, v2}, Lcom/anyandroid/samples/tasks/Base;->go(Ljava/lang/Class;II)V
    return-void
    :s2
    const-class v0, Lcom/anyandroid/samples/tasks/SoloActivity;
    const/4 v1, 0x3
    invoke-virtual {p0, v0, v1, v2}, Lcom/anyandroid/samples/tasks/Base;->go(Ljava/lang/Class;II)V
    return-void
    :s3
    invoke-virtual {p0}, Lcom/anyandroid/samples/tasks/Base;->tasks()V
    const-class v0, Lcom/anyandroid/samples/tasks/NextActivity;
    const/4 v1, 0x4
    invoke-virtual {p0, v0, v1, v2}, Lcom/anyandroid/samples/tasks/Base;->go(Ljava/lang/Class;II)V
    return-void
    :s4
    invoke-virtual {p0}, Lcom/anyandroid/samples/tasks/Base;->tasks()V
    const/4 v0, 0x1
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/tasks/Base;->moveTaskToBack(Z)Z
    return-void
    :steps
    .packed-switch 0x0
        :s0
        :s1
        :s2
        :s3
        :s4
    .end packed-switch
.end method
