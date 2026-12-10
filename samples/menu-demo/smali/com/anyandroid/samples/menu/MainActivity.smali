# Équivalent Java :
#
#   public class MainActivity extends Activity
#       implements View.OnClickListener, PopupMenu.OnMenuItemClickListener {
#     TextView label;
#
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       label = new TextView(this);
#       label.setText("Menu");
#       label.setTextSize(32);
#       label.setOnClickListener(this);
#       setContentView(label, new ViewGroup.LayoutParams(WRAP_CONTENT, WRAP_CONTENT));
#     }
#
#     @Override public void onClick(View v) {
#       PopupMenu menu = new PopupMenu(this, v);
#       menu.getMenu().add(0, 1, 0, "Copier");
#       menu.getMenu().add(0, 2, 1, "Coller");
#       menu.setOnMenuItemClickListener(this);
#       menu.show();
#       System.out.println("menu ouvert");
#     }
#
#     @Override public boolean onMenuItemClick(MenuItem item) {
#       System.out.println("choix : " + item.getTitle());
#       label.setText(item.getTitle());
#       return true;
#     }
#
#     // Menu d'options : dans le débordement de la barre d'action.
#     @Override public boolean onCreateOptionsMenu(Menu menu) {
#       menu.add("Réglages");
#       System.out.println("menu d'options créé");
#       return true;
#     }
#
#     @Override public boolean onOptionsItemSelected(MenuItem item) {
#       System.out.println("option : " + item.getTitle());
#       return true;
#     }
#   }

.class public Lcom/anyandroid/samples/menu/MainActivity;
.super Landroid/app/Activity;
.implements Landroid/view/View$OnClickListener;
.implements Landroid/widget/PopupMenu$OnMenuItemClickListener;
.source "MainActivity.java"

.field label:Landroid/widget/TextView;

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
    iput-object v0, p0, Lcom/anyandroid/samples/menu/MainActivity;->label:Landroid/widget/TextView;
    const-string v1, "Menu"
    invoke-virtual {v0, v1}, Landroid/widget/TextView;->setText(Ljava/lang/CharSequence;)V
    const/high16 v1, 0x42000000
    invoke-virtual {v0, v1}, Landroid/widget/TextView;->setTextSize(F)V
    invoke-virtual {v0, p0}, Landroid/widget/TextView;->setOnClickListener(Landroid/view/View$OnClickListener;)V
    new-instance v1, Landroid/view/ViewGroup$LayoutParams;
    const/4 v2, -0x2
    invoke-direct {v1, v2, v2}, Landroid/view/ViewGroup$LayoutParams;-><init>(II)V
    invoke-virtual {p0, v0, v1}, Lcom/anyandroid/samples/menu/MainActivity;->setContentView(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V
    return-void
.end method

.method public onClick(Landroid/view/View;)V
    .registers 8
    new-instance v0, Landroid/widget/PopupMenu;
    invoke-direct {v0, p0, p1}, Landroid/widget/PopupMenu;-><init>(Landroid/content/Context;Landroid/view/View;)V
    invoke-virtual {v0}, Landroid/widget/PopupMenu;->getMenu()Landroid/view/Menu;
    move-result-object v1
    const/4 v2, 0x0
    const/4 v3, 0x1
    const/4 v4, 0x0
    const-string v5, "Copier"
    invoke-interface {v1, v2, v3, v4, v5}, Landroid/view/Menu;->add(IIILjava/lang/CharSequence;)Landroid/view/MenuItem;
    const/4 v3, 0x2
    const/4 v4, 0x1
    const-string v5, "Coller"
    invoke-interface {v1, v2, v3, v4, v5}, Landroid/view/Menu;->add(IIILjava/lang/CharSequence;)Landroid/view/MenuItem;
    invoke-virtual {v0, p0}, Landroid/widget/PopupMenu;->setOnMenuItemClickListener(Landroid/widget/PopupMenu$OnMenuItemClickListener;)V
    invoke-virtual {v0}, Landroid/widget/PopupMenu;->show()V
    sget-object v1, Ljava/lang/System;->out:Ljava/io/PrintStream;
    const-string v2, "menu ouvert"
    invoke-virtual {v1, v2}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method

.method public onMenuItemClick(Landroid/view/MenuItem;)Z
    .registers 6
    invoke-interface {p1}, Landroid/view/MenuItem;->getTitle()Ljava/lang/CharSequence;
    move-result-object v0
    new-instance v1, Ljava/lang/StringBuilder;
    invoke-direct {v1}, Ljava/lang/StringBuilder;-><init>()V
    const-string v2, "choix : "
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v1, v0}, Ljava/lang/StringBuilder;->append(Ljava/lang/Object;)Ljava/lang/StringBuilder;
    sget-object v2, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v3
    invoke-virtual {v2, v3}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    iget-object v1, p0, Lcom/anyandroid/samples/menu/MainActivity;->label:Landroid/widget/TextView;
    invoke-virtual {v1, v0}, Landroid/widget/TextView;->setText(Ljava/lang/CharSequence;)V
    const/4 v0, 0x1
    return v0
.end method

.method public onCreateOptionsMenu(Landroid/view/Menu;)Z
    .registers 4
    const-string v0, "Réglages"
    invoke-interface {p1, v0}, Landroid/view/Menu;->add(Ljava/lang/CharSequence;)Landroid/view/MenuItem;
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    const-string v1, "menu d'options créé"
    invoke-virtual {v0, v1}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    const/4 v0, 0x1
    return v0
.end method

.method public onOptionsItemSelected(Landroid/view/MenuItem;)Z
    .registers 5
    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    const-string v1, "option : "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-interface {p1}, Landroid/view/MenuItem;->getTitle()Ljava/lang/CharSequence;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/Object;)Ljava/lang/StringBuilder;
    sget-object v1, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v2
    invoke-virtual {v1, v2}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    const/4 v0, 0x1
    return v0
.end method
