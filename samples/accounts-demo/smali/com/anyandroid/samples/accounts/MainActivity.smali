# Équivalent Java :
#
#   public class MainActivity extends Activity {
#     static final String TYPE = "com.anyandroid.demo";
#     AccountManager am;
#     Account account;
#
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       TextView text = new TextView(this);
#       text.setText("Comptes");
#       setContentView(text);
#       am = AccountManager.get(this);
#       AuthenticatorDescription[] types = am.getAuthenticatorTypes();
#       System.out.println("types : " + types.length + " " + types[0].type);
#       account = new Account("demo@example.com", TYPE);
#       System.out.println("ajout : " + am.addAccountExplicitly(account, "secret", null));
#       System.out.println("comptes : " + am.getAccountsByType(TYPE).length);
#       System.out.println("mot de passe : " + am.getPassword(account));
#       // Le service de l'authentificateur est lié par le système et appelé.
#       am.getAuthToken(account, "jeton", null, this, new Callback(1, this), null);
#     }
#
#     void step(int step, Bundle result) {
#       if (step == 1) {
#         System.out.println("jeton : " + result.getString(AccountManager.KEY_AUTHTOKEN));
#         // Le jeton est enregistré : l'authentificateur n'est plus appelé.
#         am.getAuthToken(account, "jeton", null, this, new Callback(2, this), null);
#       } else if (step == 2) {
#         System.out.println("jeton enregistré : " + result.getString(AccountManager.KEY_AUTHTOKEN));
#         am.removeAccount(account, this, new Callback(3, this), null);
#       } else {
#         System.out.println("suppression : " + result.getBoolean(AccountManager.KEY_BOOLEAN_RESULT)
#             + ", comptes " + am.getAccountsByType(TYPE).length);
#       }
#     }
#   }

.class public Lcom/anyandroid/samples/accounts/MainActivity;
.super Landroid/app/Activity;
.source "MainActivity.java"

.field am:Landroid/accounts/AccountManager;
.field account:Landroid/accounts/Account;

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method private static say(Ljava/lang/String;Ljava/lang/String;)V
    .registers 4
    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    invoke-virtual {v0, p0}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0, p1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    sget-object v1, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-virtual {v1, v0}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method

.method private count()Ljava/lang/String;
    .registers 3
    iget-object v0, p0, Lcom/anyandroid/samples/accounts/MainActivity;->am:Landroid/accounts/AccountManager;
    const-string v1, "com.anyandroid.demo"
    invoke-virtual {v0, v1}, Landroid/accounts/AccountManager;->getAccountsByType(Ljava/lang/String;)[Landroid/accounts/Account;
    move-result-object v0
    array-length v0, v0
    invoke-static {v0}, Ljava/lang/String;->valueOf(I)Ljava/lang/String;
    move-result-object v0
    return-object v0
.end method

.method private requestToken(I)V
    .registers 9
    iget-object v0, p0, Lcom/anyandroid/samples/accounts/MainActivity;->am:Landroid/accounts/AccountManager;
    iget-object v1, p0, Lcom/anyandroid/samples/accounts/MainActivity;->account:Landroid/accounts/Account;
    const-string v2, "jeton"
    const/4 v3, 0x0
    new-instance v5, Lcom/anyandroid/samples/accounts/Callback;
    invoke-direct {v5, p1, p0}, Lcom/anyandroid/samples/accounts/Callback;-><init>(ILcom/anyandroid/samples/accounts/MainActivity;)V
    const/4 v6, 0x0
    move-object v4, p0
    invoke-virtual/range {v0 .. v6}, Landroid/accounts/AccountManager;->getAuthToken(Landroid/accounts/Account;Ljava/lang/String;Landroid/os/Bundle;Landroid/app/Activity;Landroid/accounts/AccountManagerCallback;Landroid/os/Handler;)Landroid/accounts/AccountManagerFuture;
    return-void
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 8
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    new-instance v0, Landroid/widget/TextView;
    invoke-direct {v0, p0}, Landroid/widget/TextView;-><init>(Landroid/content/Context;)V
    const-string v1, "Comptes"
    invoke-virtual {v0, v1}, Landroid/widget/TextView;->setText(Ljava/lang/CharSequence;)V
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/accounts/MainActivity;->setContentView(Landroid/view/View;)V

    invoke-static {p0}, Landroid/accounts/AccountManager;->get(Landroid/content/Context;)Landroid/accounts/AccountManager;
    move-result-object v0
    iput-object v0, p0, Lcom/anyandroid/samples/accounts/MainActivity;->am:Landroid/accounts/AccountManager;

    invoke-virtual {v0}, Landroid/accounts/AccountManager;->getAuthenticatorTypes()[Landroid/accounts/AuthenticatorDescription;
    move-result-object v1
    new-instance v2, Ljava/lang/StringBuilder;
    invoke-direct {v2}, Ljava/lang/StringBuilder;-><init>()V
    array-length v3, v1
    invoke-virtual {v2, v3}, Ljava/lang/StringBuilder;->append(I)Ljava/lang/StringBuilder;
    const-string v3, " "
    invoke-virtual {v2, v3}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    const/4 v3, 0x0
    aget-object v3, v1, v3
    iget-object v3, v3, Landroid/accounts/AuthenticatorDescription;->type:Ljava/lang/String;
    invoke-virtual {v2, v3}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v2}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v2
    const-string v3, "types : "
    invoke-static {v3, v2}, Lcom/anyandroid/samples/accounts/MainActivity;->say(Ljava/lang/String;Ljava/lang/String;)V

    new-instance v1, Landroid/accounts/Account;
    const-string v2, "demo@example.com"
    const-string v3, "com.anyandroid.demo"
    invoke-direct {v1, v2, v3}, Landroid/accounts/Account;-><init>(Ljava/lang/String;Ljava/lang/String;)V
    iput-object v1, p0, Lcom/anyandroid/samples/accounts/MainActivity;->account:Landroid/accounts/Account;

    const-string v2, "secret"
    const/4 v3, 0x0
    invoke-virtual {v0, v1, v2, v3}, Landroid/accounts/AccountManager;->addAccountExplicitly(Landroid/accounts/Account;Ljava/lang/String;Landroid/os/Bundle;)Z
    move-result v2
    invoke-static {v2}, Ljava/lang/String;->valueOf(Z)Ljava/lang/String;
    move-result-object v2
    const-string v3, "ajout : "
    invoke-static {v3, v2}, Lcom/anyandroid/samples/accounts/MainActivity;->say(Ljava/lang/String;Ljava/lang/String;)V

    invoke-direct {p0}, Lcom/anyandroid/samples/accounts/MainActivity;->count()Ljava/lang/String;
    move-result-object v2
    const-string v3, "comptes : "
    invoke-static {v3, v2}, Lcom/anyandroid/samples/accounts/MainActivity;->say(Ljava/lang/String;Ljava/lang/String;)V

    invoke-virtual {v0, v1}, Landroid/accounts/AccountManager;->getPassword(Landroid/accounts/Account;)Ljava/lang/String;
    move-result-object v2
    const-string v3, "mot de passe : "
    invoke-static {v3, v2}, Lcom/anyandroid/samples/accounts/MainActivity;->say(Ljava/lang/String;Ljava/lang/String;)V

    const/4 v2, 0x1
    invoke-direct {p0, v2}, Lcom/anyandroid/samples/accounts/MainActivity;->requestToken(I)V
    return-void
.end method

.method step(ILandroid/os/Bundle;)V
    .registers 8
    const/4 v0, 0x1
    if-ne p1, v0, :not_one
    const-string v1, "authtoken"
    invoke-virtual {p2, v1}, Landroid/os/Bundle;->getString(Ljava/lang/String;)Ljava/lang/String;
    move-result-object v1
    const-string v2, "jeton : "
    invoke-static {v2, v1}, Lcom/anyandroid/samples/accounts/MainActivity;->say(Ljava/lang/String;Ljava/lang/String;)V
    const/4 v1, 0x2
    invoke-direct {p0, v1}, Lcom/anyandroid/samples/accounts/MainActivity;->requestToken(I)V
    return-void
    :not_one
    const/4 v0, 0x2
    if-ne p1, v0, :removal
    const-string v1, "authtoken"
    invoke-virtual {p2, v1}, Landroid/os/Bundle;->getString(Ljava/lang/String;)Ljava/lang/String;
    move-result-object v1
    const-string v2, "jeton enregistré : "
    invoke-static {v2, v1}, Lcom/anyandroid/samples/accounts/MainActivity;->say(Ljava/lang/String;Ljava/lang/String;)V
    iget-object v1, p0, Lcom/anyandroid/samples/accounts/MainActivity;->am:Landroid/accounts/AccountManager;
    iget-object v2, p0, Lcom/anyandroid/samples/accounts/MainActivity;->account:Landroid/accounts/Account;
    new-instance v3, Lcom/anyandroid/samples/accounts/Callback;
    const/4 v4, 0x3
    invoke-direct {v3, v4, p0}, Lcom/anyandroid/samples/accounts/Callback;-><init>(ILcom/anyandroid/samples/accounts/MainActivity;)V
    const/4 v4, 0x0
    invoke-virtual {v1, v2, p0, v3, v4}, Landroid/accounts/AccountManager;->removeAccount(Landroid/accounts/Account;Landroid/app/Activity;Landroid/accounts/AccountManagerCallback;Landroid/os/Handler;)Landroid/accounts/AccountManagerFuture;
    return-void
    :removal
    new-instance v1, Ljava/lang/StringBuilder;
    invoke-direct {v1}, Ljava/lang/StringBuilder;-><init>()V
    const-string v2, "booleanResult"
    invoke-virtual {p2, v2}, Landroid/os/Bundle;->getBoolean(Ljava/lang/String;)Z
    move-result v2
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Z)Ljava/lang/StringBuilder;
    const-string v2, ", comptes "
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-direct {p0}, Lcom/anyandroid/samples/accounts/MainActivity;->count()Ljava/lang/String;
    move-result-object v2
    invoke-virtual {v1, v2}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v1
    const-string v2, "suppression : "
    invoke-static {v2, v1}, Lcom/anyandroid/samples/accounts/MainActivity;->say(Ljava/lang/String;Ljava/lang/String;)V
    return-void
.end method
