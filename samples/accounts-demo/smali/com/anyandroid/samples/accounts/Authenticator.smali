# Équivalent Java :
#
#   public class Authenticator extends AbstractAccountAuthenticator {
#     public Authenticator(Context context) { super(context); }
#
#     @Override public Bundle getAuthToken(AccountAuthenticatorResponse response, Account account,
#         String authTokenType, Bundle options) {
#       System.out.println("authentificateur : getAuthToken " + authTokenType);
#       Bundle result = new Bundle();
#       result.putString(AccountManager.KEY_ACCOUNT_NAME, account.name);
#       result.putString(AccountManager.KEY_ACCOUNT_TYPE, account.type);
#       result.putString(AccountManager.KEY_AUTHTOKEN, "jeton-1");
#       return result;
#     }
#     // Les autres opérations ne servent pas à l'exemple ; getAccountRemovalAllowed garde
#     // la réponse par défaut d'AbstractAccountAuthenticator (suppression permise).
#     @Override public Bundle editProperties(AccountAuthenticatorResponse r, String t) { return null; }
#     @Override public Bundle addAccount(AccountAuthenticatorResponse r, String t, String a, String[] f, Bundle o) { return null; }
#     @Override public Bundle confirmCredentials(AccountAuthenticatorResponse r, Account a, Bundle o) { return null; }
#     @Override public String getAuthTokenLabel(String t) { return null; }
#     @Override public Bundle updateCredentials(AccountAuthenticatorResponse r, Account a, String t, Bundle o) { return null; }
#     // Tous les services sont connus, sauf « service_absent ».
#     @Override public Bundle hasFeatures(AccountAuthenticatorResponse r, Account a, String[] f) {
#       Bundle result = new Bundle();
#       result.putBoolean(AccountManager.KEY_BOOLEAN_RESULT, !"service_absent".equals(f[0]));
#       return result;
#     }
#   }

.class public Lcom/anyandroid/samples/accounts/Authenticator;
.super Landroid/accounts/AbstractAccountAuthenticator;
.source "Authenticator.java"

.method public constructor <init>(Landroid/content/Context;)V
    .registers 2
    invoke-direct {p0, p1}, Landroid/accounts/AbstractAccountAuthenticator;-><init>(Landroid/content/Context;)V
    return-void
.end method

.method public getAuthToken(Landroid/accounts/AccountAuthenticatorResponse;Landroid/accounts/Account;Ljava/lang/String;Landroid/os/Bundle;)Landroid/os/Bundle;
    .registers 9
    new-instance v0, Ljava/lang/StringBuilder;
    invoke-direct {v0}, Ljava/lang/StringBuilder;-><init>()V
    const-string v1, "authentificateur : getAuthToken "
    invoke-virtual {v0, v1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v0, p3}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    sget-object v1, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v0}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-virtual {v1, v0}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    new-instance v0, Landroid/os/Bundle;
    invoke-direct {v0}, Landroid/os/Bundle;-><init>()V
    const-string v1, "authAccount"
    iget-object v2, p2, Landroid/accounts/Account;->name:Ljava/lang/String;
    invoke-virtual {v0, v1, v2}, Landroid/os/Bundle;->putString(Ljava/lang/String;Ljava/lang/String;)V
    const-string v1, "accountType"
    iget-object v2, p2, Landroid/accounts/Account;->type:Ljava/lang/String;
    invoke-virtual {v0, v1, v2}, Landroid/os/Bundle;->putString(Ljava/lang/String;Ljava/lang/String;)V
    const-string v1, "authtoken"
    const-string v2, "jeton-1"
    invoke-virtual {v0, v1, v2}, Landroid/os/Bundle;->putString(Ljava/lang/String;Ljava/lang/String;)V
    return-object v0
.end method

.method public editProperties(Landroid/accounts/AccountAuthenticatorResponse;Ljava/lang/String;)Landroid/os/Bundle;
    .registers 3
    const/4 v0, 0x0
    return-object v0
.end method

.method public addAccount(Landroid/accounts/AccountAuthenticatorResponse;Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;Landroid/os/Bundle;)Landroid/os/Bundle;
    .registers 6
    const/4 v0, 0x0
    return-object v0
.end method

.method public confirmCredentials(Landroid/accounts/AccountAuthenticatorResponse;Landroid/accounts/Account;Landroid/os/Bundle;)Landroid/os/Bundle;
    .registers 4
    const/4 v0, 0x0
    return-object v0
.end method

.method public getAuthTokenLabel(Ljava/lang/String;)Ljava/lang/String;
    .registers 2
    const/4 v0, 0x0
    return-object v0
.end method

.method public updateCredentials(Landroid/accounts/AccountAuthenticatorResponse;Landroid/accounts/Account;Ljava/lang/String;Landroid/os/Bundle;)Landroid/os/Bundle;
    .registers 5
    const/4 v0, 0x0
    return-object v0
.end method

.method public hasFeatures(Landroid/accounts/AccountAuthenticatorResponse;Landroid/accounts/Account;[Ljava/lang/String;)Landroid/os/Bundle;
    .registers 8
    const/4 v0, 0x0
    aget-object v1, p3, v0
    const-string v2, "service_absent"
    invoke-virtual {v2, v1}, Ljava/lang/String;->equals(Ljava/lang/Object;)Z
    move-result v1
    xor-int/lit8 v1, v1, 0x1
    new-instance v0, Landroid/os/Bundle;
    invoke-direct {v0}, Landroid/os/Bundle;-><init>()V
    const-string v2, "booleanResult"
    invoke-virtual {v0, v2, v1}, Landroid/os/Bundle;->putBoolean(Ljava/lang/String;Z)V
    return-object v0
.end method
