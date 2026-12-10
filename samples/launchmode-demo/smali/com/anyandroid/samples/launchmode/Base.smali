# Équivalent Java : une chaîne de lancements, chaque étape lancée par la précédente.
#
#   public class Base extends Activity {
#     boolean started;
#
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       TextView text = new TextView(this);
#       text.setText(getClass().getSimpleName());
#       setContentView(text);
#     }
#
#     @Override protected void onResume() {
#       super.onResume();
#       if (!started) {
#         started = true;
#         step(getIntent().getIntExtra("n", 0));
#       }
#     }
#
#     @Override protected void onNewIntent(Intent intent) {
#       super.onNewIntent(intent);
#       int n = intent.getIntExtra("n", 0);
#       System.out.println(getClass().getSimpleName() + " reçoit l'intention " + n);
#       step(n);
#     }
#
#     void go(Class<?> c, int n, int flags) {
#       startActivity(new Intent(this, c).putExtra("n", n).addFlags(flags));
#     }
#
#     void step(int n) {
#       switch (n) {
#         case 0: go(TopActivity.class, 1, 0); break;                    // nouvelle instance
#         case 1: go(TopActivity.class, 2, 0); break;                    // singleTop : onNewIntent
#         case 2: go(MainActivity.class, 3, CLEAR_TOP | SINGLE_TOP); break;  // Top fermée, Main reçoit
#         case 3: go(PlainActivity.class, 4, NO_HISTORY); break;
#         case 4: go(TaskActivity.class, 5, 0); break;                   // Plain, sans historique, part
#         case 5: go(MainActivity.class, 6, REORDER_TO_FRONT); break;   // Main ramenée devant
#         case 6: go(TaskActivity.class, 7, 0); break;                   // singleTask : Main fermée
#         default: System.out.println("fin de la chaîne");
#       }
#     }
#   }

.class public Lcom/anyandroid/samples/launchmode/Base;
.super Landroid/app/Activity;
.source "Base.java"

.field started:Z

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 4
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    new-instance v0, Landroid/widget/TextView;
    invoke-direct {v0, p0}, Landroid/widget/TextView;-><init>(Landroid/content/Context;)V
    invoke-virtual {p0}, Ljava/lang/Object;->getClass()Ljava/lang/Class;
    move-result-object v1
    invoke-virtual {v1}, Ljava/lang/Class;->getSimpleName()Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Landroid/widget/TextView;->setText(Ljava/lang/CharSequence;)V
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/launchmode/Base;->setContentView(Landroid/view/View;)V
    return-void
.end method

.method protected onResume()V
    .registers 4
    invoke-super {p0}, Landroid/app/Activity;->onResume()V
    iget-boolean v0, p0, Lcom/anyandroid/samples/launchmode/Base;->started:Z
    if-nez v0, :done
    const/4 v0, 0x1
    iput-boolean v0, p0, Lcom/anyandroid/samples/launchmode/Base;->started:Z
    invoke-virtual {p0}, Lcom/anyandroid/samples/launchmode/Base;->getIntent()Landroid/content/Intent;
    move-result-object v0
    const-string v1, "n"
    const/4 v2, 0x0
    invoke-virtual {v0, v1, v2}, Landroid/content/Intent;->getIntExtra(Ljava/lang/String;I)I
    move-result v0
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/launchmode/Base;->step(I)V
    :done
    return-void
.end method

.method protected onNewIntent(Landroid/content/Intent;)V
    .registers 6
    invoke-super {p0, p1}, Landroid/app/Activity;->onNewIntent(Landroid/content/Intent;)V
    const-string v0, "n"
    const/4 v1, 0x0
    invoke-virtual {p1, v0, v1}, Landroid/content/Intent;->getIntExtra(Ljava/lang/String;I)I
    move-result v0
    new-instance v1, Ljava/lang/StringBuilder;
    invoke-direct {v1}, Ljava/lang/StringBuilder;-><init>()V
    invoke-virtual {p0}, Ljava/lang/Object;->getClass()Ljava/lang/Class;
    move-result-object v2
    invoke-virtual {v2}, Ljava/lang/Class;->getSimpleName()Ljava/lang/String;
    move-result-object v2
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const-string v2, " reçoit l'intention "
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v1, v0}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    sget-object v2, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v3
    invoke-virtual {v2, v3}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/launchmode/Base;->step(I)V
    return-void
.end method

.method go(Ljava/lang/Class;II)V
    .registers 6
    new-instance v0, Landroid/content/Intent;
    invoke-direct {v0, p0, p1}, Landroid/content/Intent;-><init>(Landroid/content/Context;Ljava/lang/Class;)V
    const-string v1, "n"
    invoke-virtual {v0, v1, p2}, Landroid/content/Intent;->putExtra(Ljava/lang/String;I)Landroid/content/Intent;
    invoke-virtual {v0, p3}, Landroid/content/Intent;->addFlags(I)Landroid/content/Intent;
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/launchmode/Base;->startActivity(Landroid/content/Intent;)V
    return-void
.end method

.method step(I)V
    .registers 5
    const/4 v2, 0x0
    if-nez p1, :s1
    const-class v0, Lcom/anyandroid/samples/launchmode/TopActivity;
    const/4 v1, 0x1
    invoke-virtual {p0, v0, v1, v2}, Lcom/anyandroid/samples/launchmode/Base;->go(Ljava/lang/Class;II)V
    return-void
    :s1
    const/4 v1, 0x1
    if-ne p1, v1, :s2
    const-class v0, Lcom/anyandroid/samples/launchmode/TopActivity;
    const/4 v1, 0x2
    invoke-virtual {p0, v0, v1, v2}, Lcom/anyandroid/samples/launchmode/Base;->go(Ljava/lang/Class;II)V
    return-void
    :s2
    const/4 v1, 0x2
    if-ne p1, v1, :s3
    const-class v0, Lcom/anyandroid/samples/launchmode/MainActivity;
    const/4 v1, 0x3
    const v2, 0x24000000
    invoke-virtual {p0, v0, v1, v2}, Lcom/anyandroid/samples/launchmode/Base;->go(Ljava/lang/Class;II)V
    return-void
    :s3
    const/4 v1, 0x3
    if-ne p1, v1, :s4
    const-class v0, Lcom/anyandroid/samples/launchmode/PlainActivity;
    const/4 v1, 0x4
    const/high16 v2, 0x40000000
    invoke-virtual {p0, v0, v1, v2}, Lcom/anyandroid/samples/launchmode/Base;->go(Ljava/lang/Class;II)V
    return-void
    :s4
    const/4 v1, 0x4
    if-ne p1, v1, :s5
    const-class v0, Lcom/anyandroid/samples/launchmode/TaskActivity;
    const/4 v1, 0x5
    invoke-virtual {p0, v0, v1, v2}, Lcom/anyandroid/samples/launchmode/Base;->go(Ljava/lang/Class;II)V
    return-void
    :s5
    const/4 v1, 0x5
    if-ne p1, v1, :s6
    const-class v0, Lcom/anyandroid/samples/launchmode/MainActivity;
    const/4 v1, 0x6
    const/high16 v2, 0x20000
    invoke-virtual {p0, v0, v1, v2}, Lcom/anyandroid/samples/launchmode/Base;->go(Ljava/lang/Class;II)V
    return-void
    :s6
    const/4 v1, 0x6
    if-ne p1, v1, :end
    const-class v0, Lcom/anyandroid/samples/launchmode/TaskActivity;
    const/4 v1, 0x7
    invoke-virtual {p0, v0, v1, v2}, Lcom/anyandroid/samples/launchmode/Base;->go(Ljava/lang/Class;II)V
    return-void
    :end
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    const-string v1, "fin de la chaîne"
    invoke-virtual {v0, v1}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method
