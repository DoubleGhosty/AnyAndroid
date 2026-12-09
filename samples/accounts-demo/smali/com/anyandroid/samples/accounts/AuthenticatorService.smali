# Équivalent Java :
#
#   public class AuthenticatorService extends Service {
#     @Override public IBinder onBind(Intent intent) { return new Authenticator(this).getIBinder(); }
#   }

.class public Lcom/anyandroid/samples/accounts/AuthenticatorService;
.super Landroid/app/Service;
.source "AuthenticatorService.java"

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Service;-><init>()V
    return-void
.end method

.method public onBind(Landroid/content/Intent;)Landroid/os/IBinder;
    .registers 3
    new-instance v0, Lcom/anyandroid/samples/accounts/Authenticator;
    invoke-direct {v0, p0}, Lcom/anyandroid/samples/accounts/Authenticator;-><init>(Landroid/content/Context;)V
    invoke-virtual {v0}, Landroid/accounts/AbstractAccountAuthenticator;->getIBinder()Landroid/os/IBinder;
    move-result-object v0
    return-object v0
.end method
