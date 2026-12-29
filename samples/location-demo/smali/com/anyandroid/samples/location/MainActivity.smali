# Équivalent Java :
#
#   public class MainActivity extends Activity implements LocationListener {
#     private TextView state;
#     private LocationManager manager;
#     private boolean asked;
#
#     @Override protected void onCreate(Bundle saved) {
#       super.onCreate(saved);
#       state = new TextView(this);
#       state.setTextSize(24);
#       setContentView(state);
#       show("Position : pas encore demandée", 0xFF808080);
#       manager = getSystemService(LocationManager.class);
#       grantItself();
#     }
#
#     // What the probes of the host do for themselves (ProcessLauncher.permissionFromProbe): refused to an application,
#     // the dialog of the permission comes all the same.
#     private void grantItself() {
#       Parcel data = Parcel.obtain(), reply = Parcel.obtain();
#       data.writeString("com.anyandroid.samples.location");
#       data.writeString(ACCESS_COARSE_LOCATION);
#       data.writeInt(1);
#       try {
#         ServiceManager.getService("aa.launcher").transact(3, data, reply, 0);
#         reply.readException();
#       } catch (SecurityException e) {
#         System.out.println("permission prise sans l'utilisateur : refusé");
#       }
#     }
#
#     @Override protected void onResume() {
#       super.onResume();
#       if (checkSelfPermission(ACCESS_COARSE_LOCATION) == PackageManager.PERMISSION_GRANTED) {
#         show("Position : attendue", 0xFF808080);
#         manager.requestLocationUpdates("fused", 1000, 0, this);
#       } else if (!asked) {
#         asked = true;
#         requestPermissions(new String[] {ACCESS_FINE_LOCATION, ACCESS_COARSE_LOCATION}, 7);
#       } else {
#         System.out.println("position refusée");
#         show("Position : refusée", 0xFFC00000);
#       }
#     }
#
#     @Override protected void onPause() {
#       super.onPause();
#       manager.removeUpdates(this);
#     }
#
#     // The position is shown, never printed. Green: as measured; orange: made approximate (LocationFudger says 2000 m).
#     @Override public void onLocationChanged(Location l) {
#       boolean precise = l.getAccuracy() < 2000;
#       System.out.println(precise ? "position précise reçue" : "position approchée reçue");
#       show(String.format("%.4f, %.4f à %.0f m près", l.getLatitude(), l.getLongitude(), l.getAccuracy()),
#           precise ? 0xFF00A000 : 0xFFE08000);
#     }
#
#     private void show(String text, int color) {
#       state.setText(text);
#       state.setBackgroundColor(color);
#     }
#   }

.class public Lcom/anyandroid/samples/location/MainActivity;
.super Landroid/app/Activity;
.implements Landroid/location/LocationListener;
.source "MainActivity.java"

.field private state:Landroid/widget/TextView;
.field private manager:Landroid/location/LocationManager;
.field private asked:Z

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
    iput-object v0, p0, Lcom/anyandroid/samples/location/MainActivity;->state:Landroid/widget/TextView;
    const/high16 v1, 0x41c00000
    invoke-virtual {v0, v1}, Landroid/widget/TextView;->setTextSize(F)V
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/location/MainActivity;->setContentView(Landroid/view/View;)V
    const-string v0, "Position : pas encore demandée"
    const v1, -0x7f7f80
    invoke-direct {p0, v0, v1}, Lcom/anyandroid/samples/location/MainActivity;->show(Ljava/lang/String;I)V
    const-string v0, "location"
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/location/MainActivity;->getSystemService(Ljava/lang/String;)Ljava/lang/Object;
    move-result-object v0
    check-cast v0, Landroid/location/LocationManager;
    iput-object v0, p0, Lcom/anyandroid/samples/location/MainActivity;->manager:Landroid/location/LocationManager;
    invoke-direct {p0}, Lcom/anyandroid/samples/location/MainActivity;->grantItself()V
    return-void
.end method

.method private grantItself()V
    .registers 7
    invoke-static {}, Landroid/os/Parcel;->obtain()Landroid/os/Parcel;
    move-result-object v2
    invoke-static {}, Landroid/os/Parcel;->obtain()Landroid/os/Parcel;
    move-result-object v3
    const-string v0, "com.anyandroid.samples.location"
    invoke-virtual {v2, v0}, Landroid/os/Parcel;->writeString(Ljava/lang/String;)V
    const-string v0, "android.permission.ACCESS_COARSE_LOCATION"
    invoke-virtual {v2, v0}, Landroid/os/Parcel;->writeString(Ljava/lang/String;)V
    const/4 v0, 0x1
    invoke-virtual {v2, v0}, Landroid/os/Parcel;->writeInt(I)V
    :try_start
    const-string v0, "aa.launcher"
    invoke-static {v0}, Landroid/os/ServiceManager;->getService(Ljava/lang/String;)Landroid/os/IBinder;
    move-result-object v0
    const/4 v1, 0x3
    const/4 v4, 0x0
    invoke-interface {v0, v1, v2, v3, v4}, Landroid/os/IBinder;->transact(ILandroid/os/Parcel;Landroid/os/Parcel;I)Z
    invoke-virtual {v3}, Landroid/os/Parcel;->readException()V
    :try_end
    .catch Ljava/lang/SecurityException; {:try_start .. :try_end} :refused
    return-void
    :refused
    move-exception v0
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    const-string v1, "permission prise sans l'utilisateur : refusé"
    invoke-virtual {v0, v1}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method

.method protected onResume()V
    .registers 8
    invoke-super {p0}, Landroid/app/Activity;->onResume()V
    const-string v0, "android.permission.ACCESS_COARSE_LOCATION"
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/location/MainActivity;->checkSelfPermission(Ljava/lang/String;)I
    move-result v1
    if-nez v1, :missing
    const-string v0, "Position : attendue"
    const v1, -0x7f7f80
    invoke-direct {p0, v0, v1}, Lcom/anyandroid/samples/location/MainActivity;->show(Ljava/lang/String;I)V
    iget-object v0, p0, Lcom/anyandroid/samples/location/MainActivity;->manager:Landroid/location/LocationManager;
    const-string v1, "fused"
    const-wide/16 v2, 0x3e8
    const/4 v4, 0x0
    move-object v5, p0
    invoke-virtual/range {v0 .. v5}, Landroid/location/LocationManager;->requestLocationUpdates(Ljava/lang/String;JFLandroid/location/LocationListener;)V
    return-void
    :missing
    iget-boolean v1, p0, Lcom/anyandroid/samples/location/MainActivity;->asked:Z
    if-nez v1, :refused
    const/4 v1, 0x1
    iput-boolean v1, p0, Lcom/anyandroid/samples/location/MainActivity;->asked:Z
    const/4 v2, 0x2
    new-array v2, v2, [Ljava/lang/String;
    aput-object v0, v2, v1
    const/4 v1, 0x0
    const-string v0, "android.permission.ACCESS_FINE_LOCATION"
    aput-object v0, v2, v1
    const/4 v1, 0x7
    invoke-virtual {p0, v2, v1}, Lcom/anyandroid/samples/location/MainActivity;->requestPermissions([Ljava/lang/String;I)V
    return-void
    :refused
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    const-string v1, "position refusée"
    invoke-virtual {v0, v1}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    const-string v0, "Position : refusée"
    const/high16 v1, -0x400000
    invoke-direct {p0, v0, v1}, Lcom/anyandroid/samples/location/MainActivity;->show(Ljava/lang/String;I)V
    return-void
.end method

.method protected onPause()V
    .registers 2
    invoke-super {p0}, Landroid/app/Activity;->onPause()V
    iget-object v0, p0, Lcom/anyandroid/samples/location/MainActivity;->manager:Landroid/location/LocationManager;
    invoke-virtual {v0, p0}, Landroid/location/LocationManager;->removeUpdates(Landroid/location/LocationListener;)V
    return-void
.end method

.method public onLocationChanged(Landroid/location/Location;)V
    .registers 9
    const/4 v0, 0x3
    new-array v0, v0, [Ljava/lang/Object;
    const/4 v1, 0x0
    invoke-virtual {p1}, Landroid/location/Location;->getLatitude()D
    move-result-wide v2
    invoke-static {v2, v3}, Ljava/lang/Double;->valueOf(D)Ljava/lang/Double;
    move-result-object v2
    aput-object v2, v0, v1
    const/4 v1, 0x1
    invoke-virtual {p1}, Landroid/location/Location;->getLongitude()D
    move-result-wide v2
    invoke-static {v2, v3}, Ljava/lang/Double;->valueOf(D)Ljava/lang/Double;
    move-result-object v2
    aput-object v2, v0, v1
    const/4 v1, 0x2
    invoke-virtual {p1}, Landroid/location/Location;->getAccuracy()F
    move-result v4
    invoke-static {v4}, Ljava/lang/Float;->valueOf(F)Ljava/lang/Float;
    move-result-object v2
    aput-object v2, v0, v1
    const-string v1, "%.4f, %.4f à %.0f m près"
    invoke-static {v1, v0}, Ljava/lang/String;->format(Ljava/lang/String;[Ljava/lang/Object;)Ljava/lang/String;
    move-result-object v0
    const/high16 v1, 0x44fa0000
    cmpg-float v1, v4, v1
    if-gez v1, :approximate
    const-string v2, "position précise reçue"
    const v3, -0xff6000
    goto :tell
    :approximate
    const-string v2, "position approchée reçue"
    const v3, -0x1f8000
    :tell
    sget-object v1, Ljava/lang/System;->out:Ljava/io/PrintStream;
    invoke-virtual {v1, v2}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    invoke-direct {p0, v0, v3}, Lcom/anyandroid/samples/location/MainActivity;->show(Ljava/lang/String;I)V
    return-void
.end method

.method private show(Ljava/lang/String;I)V
    .registers 4
    iget-object v0, p0, Lcom/anyandroid/samples/location/MainActivity;->state:Landroid/widget/TextView;
    invoke-virtual {v0, p1}, Landroid/widget/TextView;->setText(Ljava/lang/CharSequence;)V
    invoke-virtual {v0, p2}, Landroid/widget/TextView;->setBackgroundColor(I)V
    return-void
.end method
