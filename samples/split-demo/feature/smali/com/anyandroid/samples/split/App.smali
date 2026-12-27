# Équivalent Java :
#
#   public class App extends Application {
#     @Override public void onCreate() {
#       super.onCreate();
#       BufferedReader r = new BufferedReader(new InputStreamReader(getAssets().open("feature.txt")));
#       Log.i("SplitDemo", r.readLine());
#     }
#   }

.class public Lcom/anyandroid/samples/split/App;
.super Landroid/app/Application;
.source "App.java"

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Application;-><init>()V
    return-void
.end method

.method public onCreate()V
    .registers 5
    invoke-super {p0}, Landroid/app/Application;->onCreate()V
    invoke-virtual {p0}, Lcom/anyandroid/samples/split/App;->getAssets()Landroid/content/res/AssetManager;
    move-result-object v0
    const-string v1, "feature.txt"
    invoke-virtual {v0, v1}, Landroid/content/res/AssetManager;->open(Ljava/lang/String;)Ljava/io/InputStream;
    move-result-object v0
    new-instance v1, Ljava/io/InputStreamReader;
    invoke-direct {v1, v0}, Ljava/io/InputStreamReader;-><init>(Ljava/io/InputStream;)V
    new-instance v2, Ljava/io/BufferedReader;
    invoke-direct {v2, v1}, Ljava/io/BufferedReader;-><init>(Ljava/io/Reader;)V
    invoke-virtual {v2}, Ljava/io/BufferedReader;->readLine()Ljava/lang/String;
    move-result-object v1
    const-string v0, "SplitDemo"
    invoke-static {v0, v1}, Landroid/util/Log;->i(Ljava/lang/String;Ljava/lang/String;)I
    return-void
.end method
