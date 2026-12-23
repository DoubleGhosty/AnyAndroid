# Équivalent Java :
#
#   public class MainActivity extends Activity {
#     private TextView state;
#     private boolean asked;
#
#     @Override protected void onCreate(Bundle saved) {
#       super.onCreate(saved);
#       state = new TextView(this);
#       show();
#       setContentView(state);
#       System.out.println("au départ : CAMERA " + label(checkSelfPermission(CAMERA))
#           + ", INTERNET " + label(checkSelfPermission(INTERNET)));
#     }
#
#     @Override protected void onResume() {
#       super.onResume();
#       if (asked) return;
#       asked = true;
#       if (checkSelfPermission(CAMERA) != PackageManager.PERMISSION_GRANTED) {
#         requestPermissions(new String[] {CAMERA}, 7);
#       } else {
#         System.out.println("CAMERA déjà accordée");
#       }
#     }
#
#     @Override public void onRequestPermissionsResult(int code, String[] permissions, int[] results) {
#       System.out.println("demande " + code + " : "
#           + (results.length == 0 ? "annulée" : permissions[0] + " " + label(results[0]))
#           + ", checkSelfPermission " + label(checkSelfPermission(CAMERA)));
#       show();
#     }
#
#     // The whole window: grey before any answer, green when CAMERA is granted, red otherwise.
#     private void show() {
#       boolean granted = checkSelfPermission(CAMERA) == PackageManager.PERMISSION_GRANTED;
#       state.setText("Caméra : " + label(checkSelfPermission(CAMERA)));
#       state.setBackgroundColor(granted ? 0xFF00A000 : asked ? 0xFFC00000 : 0xFF808080);
#     }
#
#     private static String label(int result) {
#       return result == PackageManager.PERMISSION_GRANTED ? "accordée" : "refusée";
#     }
#   }

.class public Lcom/anyandroid/samples/permission/MainActivity;
.super Landroid/app/Activity;
.source "MainActivity.java"

.field private state:Landroid/widget/TextView;
.field private asked:Z

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 5
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    new-instance v0, Landroid/widget/TextView;
    invoke-direct {v0, p0}, Landroid/widget/TextView;-><init>(Landroid/content/Context;)V
    iput-object v0, p0, Lcom/anyandroid/samples/permission/MainActivity;->state:Landroid/widget/TextView;
    invoke-direct {p0}, Lcom/anyandroid/samples/permission/MainActivity;->show()V
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/permission/MainActivity;->setContentView(Landroid/view/View;)V

    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    const-string v1, "au départ : CAMERA "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const-string v1, "android.permission.CAMERA"
    invoke-virtual {p0, v1}, Lcom/anyandroid/samples/permission/MainActivity;->checkSelfPermission(Ljava/lang/String;)I
    move-result v1
    invoke-static {v1}, Lcom/anyandroid/samples/permission/MainActivity;->label(I)Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const-string v1, ", INTERNET "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const-string v1, "android.permission.INTERNET"
    invoke-virtual {p0, v1}, Lcom/anyandroid/samples/permission/MainActivity;->checkSelfPermission(Ljava/lang/String;)I
    move-result v1
    invoke-static {v1}, Lcom/anyandroid/samples/permission/MainActivity;->label(I)Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    sget-object v1, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v2
    invoke-virtual {v1, v2}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method

.method protected onResume()V
    .registers 5
    invoke-super {p0}, Landroid/app/Activity;->onResume()V
    iget-boolean v0, p0, Lcom/anyandroid/samples/permission/MainActivity;->asked:Z
    if-nez v0, :done
    const/4 v0, 0x1
    iput-boolean v0, p0, Lcom/anyandroid/samples/permission/MainActivity;->asked:Z
    const-string v1, "android.permission.CAMERA"
    invoke-virtual {p0, v1}, Lcom/anyandroid/samples/permission/MainActivity;->checkSelfPermission(Ljava/lang/String;)I
    move-result v2
    if-eqz v2, :granted
    const/4 v2, 0x1
    new-array v2, v2, [Ljava/lang/String;
    const/4 v3, 0x0
    aput-object v1, v2, v3
    const/4 v3, 0x7
    invoke-virtual {p0, v2, v3}, Lcom/anyandroid/samples/permission/MainActivity;->requestPermissions([Ljava/lang/String;I)V
    goto :done
    :granted
    sget-object v1, Ljava/lang/System;->out:Ljava/io/PrintStream;
    const-string v2, "CAMERA déjà accordée"
    invoke-virtual {v1, v2}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    :done
    return-void
.end method

.method public onRequestPermissionsResult(I[Ljava/lang/String;[I)V
    .registers 8
    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    const-string v1, "demande "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0, p1}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v1, " : "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    array-length v1, p3
    if-nez v1, :answered
    const-string v1, "annulée"
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    goto :check
    :answered
    const/4 v1, 0x0
    aget-object v2, p2, v1
    invoke-virtual {v0, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const-string v2, " "
    invoke-virtual {v0, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    aget v2, p3, v1
    invoke-static {v2}, Lcom/anyandroid/samples/permission/MainActivity;->label(I)Ljava/lang/String;
    move-result-object v2
    invoke-virtual {v0, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    :check
    const-string v1, ", checkSelfPermission "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const-string v1, "android.permission.CAMERA"
    invoke-virtual {p0, v1}, Lcom/anyandroid/samples/permission/MainActivity;->checkSelfPermission(Ljava/lang/String;)I
    move-result v1
    invoke-static {v1}, Lcom/anyandroid/samples/permission/MainActivity;->label(I)Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    sget-object v1, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v2
    invoke-virtual {v1, v2}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    invoke-direct {p0}, Lcom/anyandroid/samples/permission/MainActivity;->show()V
    return-void
.end method

.method private show()V
    .registers 6
    const-string v0, "android.permission.CAMERA"
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/permission/MainActivity;->checkSelfPermission(Ljava/lang/String;)I
    move-result v0
    iget-object v1, p0, Lcom/anyandroid/samples/permission/MainActivity;->state:Landroid/widget/TextView;
    new-instance v2, Ljava/lang/StringBuilder;
    invoke-direct {v2}, Ljava/lang/StringBuilder;-><init>()V
    const-string v3, "Caméra : "
    invoke-virtual {v2, v3}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-static {v0}, Lcom/anyandroid/samples/permission/MainActivity;->label(I)Ljava/lang/String;
    move-result-object v3
    invoke-virtual {v2, v3}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v2}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v2
    invoke-virtual {v1, v2}, Landroid/widget/TextView;->setText(Ljava/lang/CharSequence;)V
    if-eqz v0, :green
    iget-boolean v0, p0, Lcom/anyandroid/samples/permission/MainActivity;->asked:Z
    if-nez v0, :red
    const v0, -0x7f7f80
    goto :paint
    :red
    const/high16 v0, -0x400000
    goto :paint
    :green
    const v0, -0xff6000
    :paint
    invoke-virtual {v1, v0}, Landroid/widget/TextView;->setBackgroundColor(I)V
    return-void
.end method

.method private static label(I)Ljava/lang/String;
    .registers 2
    if-eqz p0, :granted
    const-string v0, "refusée"
    return-object v0
    :granted
    const-string v0, "accordée"
    return-object v0
.end method
