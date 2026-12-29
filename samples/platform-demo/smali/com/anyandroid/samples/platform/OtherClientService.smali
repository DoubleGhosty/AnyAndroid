# In a process of its own: a client of the "gps" provider, which the process ends with ("fin" in the intent).
#
#   public class OtherClientService extends Service implements LocationListener {
#     @Override public int onStartCommand(Intent intent, int flags, int id) {
#       if (intent.hasExtra("fin")) Process.killProcess(Process.myPid());
#       else getSystemService(LocationManager.class).requestLocationUpdates("gps", 5000, 0, this);
#       return START_NOT_STICKY;
#     }
#   }
.class public Lcom/anyandroid/samples/platform/OtherClientService;
.super Landroid/app/Service;
.implements Landroid/location/LocationListener;

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Service;-><init>()V
    return-void
.end method

.method public onBind(Landroid/content/Intent;)Landroid/os/IBinder;
    .registers 3
    const/4 v0, 0x0
    return-object v0
.end method

.method public onLocationChanged(Landroid/location/Location;)V
    .registers 2
    return-void
.end method

.method public onStartCommand(Landroid/content/Intent;II)I
    .registers 11
    const-string v0, "fin"
    invoke-virtual {p1, v0}, Landroid/content/Intent;->hasExtra(Ljava/lang/String;)Z
    move-result v0
    if-eqz v0, :register
    invoke-static {}, Landroid/os/Process;->myPid()I
    move-result v0
    invoke-static {v0}, Landroid/os/Process;->killProcess(I)V
    goto :done
    :register
    const-string v0, "location"
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/platform/OtherClientService;->getSystemService(Ljava/lang/String;)Ljava/lang/Object;
    move-result-object v0
    check-cast v0, Landroid/location/LocationManager;
    const-string v1, "gps"
    const-wide/16 v2, 0x1388
    const/4 v4, 0x0
    move-object v5, p0
    invoke-virtual/range {v0 .. v5}, Landroid/location/LocationManager;->requestLocationUpdates(Ljava/lang/String;JFLandroid/location/LocationListener;)V
    :done
    const/4 v0, 0x2
    return v0
.end method
