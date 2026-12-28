# Équivalent Java :
#
#   public class MainActivity extends Activity {
#     static { System.loadLibrary("nativeimages"); }
#     // Decodes the assets into `picture`, writes it to `path` as a PNG; fills the others.
#     private static native void draw(AssetManager assets, Bitmap picture, Bitmap colors, Bitmap mask, Bitmap half, String path);
#
#     private static Bitmap bitmap(int width, int height, Bitmap.Config config) { return Bitmap.createBitmap(width, height, config); }
#     private static void log(String what, Bitmap b, int x) { Log.i("native-images", what + Integer.toHexString(b.getPixel(x, 0))); }
#     private void show(LinearLayout layout, Bitmap b, int height) {
#       ImageView view = new ImageView(this);
#       view.setScaleType(ImageView.ScaleType.FIT_XY);
#       view.setImageBitmap(b);
#       layout.addView(view, new LinearLayout.LayoutParams(1000, height));
#     }
#     @Override protected void onCreate(Bundle state) {
#       super.onCreate(state);
#       Bitmap picture = bitmap(500, 300, ARGB_8888), colors = bitmap(4, 1, RGB_565), mask = bitmap(4, 1, ALPHA_8),
#              half = bitmap(1, 1, RGBA_F16);
#       String path = getFilesDir().getPath() + "/picture.png";
#       draw(getAssets(), picture, colors, mask, half, path);
#       log("RGB_565 vu de Java : ", colors, 1);
#       log("ALPHA_8 vu de Java : ", mask, 2);
#       log("RGBA_F16 vu de Java : ", half, 0);
#       LinearLayout layout = new LinearLayout(this);
#       layout.setOrientation(LinearLayout.VERTICAL);
#       show(layout, picture, 600);
#       show(layout, BitmapFactory.decodeFile(path), 600);    // what AndroidBitmap_compress wrote
#       show(layout, colors, 200);
#       setContentView(layout);
#     }
#   }

.class public Lcom/anyandroid/samples/nativeimages/MainActivity;
.super Landroid/app/Activity;
.source "MainActivity.java"

.method static constructor <clinit>()V
    .registers 1
    const-string v0, "nativeimages"
    invoke-static {v0}, Ljava/lang/System;->loadLibrary(Ljava/lang/String;)V
    return-void
.end method

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method private static native draw(Landroid/content/res/AssetManager;Landroid/graphics/Bitmap;Landroid/graphics/Bitmap;Landroid/graphics/Bitmap;Landroid/graphics/Bitmap;Ljava/lang/String;)V
.end method

.method private static log(Ljava/lang/String;Landroid/graphics/Bitmap;I)V
    .registers 6
    const/4 v0, 0x0
    invoke-virtual {p1, p2, v0}, Landroid/graphics/Bitmap;->getPixel(II)I
    move-result v0
    invoke-static {v0}, Ljava/lang/Integer;->toHexString(I)Ljava/lang/String;
    move-result-object v0
    invoke-virtual {p0, v0}, Ljava/lang/String;->concat(Ljava/lang/String;)Ljava/lang/String;
    move-result-object v0
    const-string v1, "native-images"
    invoke-static {v1, v0}, Landroid/util/Log;->i(Ljava/lang/String;Ljava/lang/String;)I
    return-void
.end method

.method private show(Landroid/widget/LinearLayout;Landroid/graphics/Bitmap;I)V
    .registers 7
    new-instance v0, Landroid/widget/ImageView;
    invoke-direct {v0, p0}, Landroid/widget/ImageView;-><init>(Landroid/content/Context;)V
    sget-object v1, Landroid/widget/ImageView$ScaleType;->FIT_XY:Landroid/widget/ImageView$ScaleType;
    invoke-virtual {v0, v1}, Landroid/widget/ImageView;->setScaleType(Landroid/widget/ImageView$ScaleType;)V
    invoke-virtual {v0, p2}, Landroid/widget/ImageView;->setImageBitmap(Landroid/graphics/Bitmap;)V
    new-instance v1, Landroid/widget/LinearLayout$LayoutParams;
    const/16 v2, 0x3e8
    invoke-direct {v1, v2, p3}, Landroid/widget/LinearLayout$LayoutParams;-><init>(II)V
    invoke-virtual {p1, v0, v1}, Landroid/widget/LinearLayout;->addView(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V
    return-void
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 11
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    const/16 v0, 0x1f4
    const/16 v1, 0x12c
    sget-object v2, Landroid/graphics/Bitmap$Config;->ARGB_8888:Landroid/graphics/Bitmap$Config;
    invoke-static {v0, v1, v2}, Landroid/graphics/Bitmap;->createBitmap(IILandroid/graphics/Bitmap$Config;)Landroid/graphics/Bitmap;
    move-result-object v3
    const/4 v0, 0x4
    const/4 v1, 0x1
    sget-object v2, Landroid/graphics/Bitmap$Config;->RGB_565:Landroid/graphics/Bitmap$Config;
    invoke-static {v0, v1, v2}, Landroid/graphics/Bitmap;->createBitmap(IILandroid/graphics/Bitmap$Config;)Landroid/graphics/Bitmap;
    move-result-object v4
    sget-object v2, Landroid/graphics/Bitmap$Config;->ALPHA_8:Landroid/graphics/Bitmap$Config;
    invoke-static {v0, v1, v2}, Landroid/graphics/Bitmap;->createBitmap(IILandroid/graphics/Bitmap$Config;)Landroid/graphics/Bitmap;
    move-result-object v5
    sget-object v2, Landroid/graphics/Bitmap$Config;->RGBA_F16:Landroid/graphics/Bitmap$Config;
    invoke-static {v1, v1, v2}, Landroid/graphics/Bitmap;->createBitmap(IILandroid/graphics/Bitmap$Config;)Landroid/graphics/Bitmap;
    move-result-object v6
    invoke-virtual {p0}, Lcom/anyandroid/samples/nativeimages/MainActivity;->getFilesDir()Ljava/io/File;
    move-result-object v0
    invoke-virtual {v0}, Ljava/io/File;->getPath()Ljava/lang/String;
    move-result-object v0
    const-string v1, "/picture.png"
    invoke-virtual {v0, v1}, Ljava/lang/String;->concat(Ljava/lang/String;)Ljava/lang/String;
    move-result-object v7
    invoke-virtual {p0}, Lcom/anyandroid/samples/nativeimages/MainActivity;->getAssets()Landroid/content/res/AssetManager;
    move-result-object v2
    invoke-static/range {v2 .. v7}, Lcom/anyandroid/samples/nativeimages/MainActivity;->draw(Landroid/content/res/AssetManager;Landroid/graphics/Bitmap;Landroid/graphics/Bitmap;Landroid/graphics/Bitmap;Landroid/graphics/Bitmap;Ljava/lang/String;)V
    const-string v0, "RGB_565 vu de Java : "
    const/4 v1, 0x1
    invoke-static {v0, v4, v1}, Lcom/anyandroid/samples/nativeimages/MainActivity;->log(Ljava/lang/String;Landroid/graphics/Bitmap;I)V
    const-string v0, "ALPHA_8 vu de Java : "
    const/4 v1, 0x2
    invoke-static {v0, v5, v1}, Lcom/anyandroid/samples/nativeimages/MainActivity;->log(Ljava/lang/String;Landroid/graphics/Bitmap;I)V
    const-string v0, "RGBA_F16 vu de Java : "
    const/4 v1, 0x0
    invoke-static {v0, v6, v1}, Lcom/anyandroid/samples/nativeimages/MainActivity;->log(Ljava/lang/String;Landroid/graphics/Bitmap;I)V
    new-instance v0, Landroid/widget/LinearLayout;
    invoke-direct {v0, p0}, Landroid/widget/LinearLayout;-><init>(Landroid/content/Context;)V
    const/4 v1, 0x1
    invoke-virtual {v0, v1}, Landroid/widget/LinearLayout;->setOrientation(I)V
    const/16 v1, 0x258
    invoke-direct {p0, v0, v3, v1}, Lcom/anyandroid/samples/nativeimages/MainActivity;->show(Landroid/widget/LinearLayout;Landroid/graphics/Bitmap;I)V
    invoke-static {v7}, Landroid/graphics/BitmapFactory;->decodeFile(Ljava/lang/String;)Landroid/graphics/Bitmap;
    move-result-object v2
    invoke-direct {p0, v0, v2, v1}, Lcom/anyandroid/samples/nativeimages/MainActivity;->show(Landroid/widget/LinearLayout;Landroid/graphics/Bitmap;I)V
    const/16 v1, 0xc8
    invoke-direct {p0, v0, v4, v1}, Lcom/anyandroid/samples/nativeimages/MainActivity;->show(Landroid/widget/LinearLayout;Landroid/graphics/Bitmap;I)V
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/nativeimages/MainActivity;->setContentView(Landroid/view/View;)V
    return-void
.end method
