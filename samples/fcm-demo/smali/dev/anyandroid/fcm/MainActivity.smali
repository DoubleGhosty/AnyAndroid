# Équivalent Java :
#
#   public class MainActivity extends Activity {
#     static TextView text;
#
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       text = new TextView(this);
#       text.setTextSize(28);
#       text.setText("En attente d'un message");
#       setContentView(text);
#     }
#
#     static void show(String line) {
#       if (text != null) text.setText(line);
#     }
#   }

.class public Ldev/anyandroid/fcm/MainActivity;
.super Landroid/app/Activity;
.source "MainActivity.java"

.field static text:Landroid/widget/TextView;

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
    sput-object v0, Ldev/anyandroid/fcm/MainActivity;->text:Landroid/widget/TextView;
    const/high16 v1, 0x41e00000    # 28.0f
    invoke-virtual {v0, v1}, Landroid/widget/TextView;->setTextSize(F)V
    const-string v1, "En attente d'un message"
    invoke-virtual {v0, v1}, Landroid/widget/TextView;->setText(Ljava/lang/CharSequence;)V
    invoke-virtual {p0, v0}, Landroid/app/Activity;->setContentView(Landroid/view/View;)V
    return-void
.end method

.method static show(Ljava/lang/String;)V
    .registers 2
    sget-object v0, Ldev/anyandroid/fcm/MainActivity;->text:Landroid/widget/TextView;
    if-eqz v0, :none
    invoke-virtual {v0, p0}, Landroid/widget/TextView;->setText(Ljava/lang/CharSequence;)V
    :none
    return-void
.end method
