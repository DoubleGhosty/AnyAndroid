# Équivalent Java :
#
#   public class MainActivity extends Activity
#       implements SurfaceHolder.Callback, View.OnClickListener, ImageReader.OnImageAvailableListener {
#     private SurfaceView screen;
#     private ImageView photo;
#     private ImageReader reader;
#     private CameraDevice camera;
#     private CameraCaptureSession session;
#     private boolean asked, resumed, ready;
#
#     @Override protected void onCreate(Bundle saved) {
#       super.onCreate(saved);
#       LinearLayout both = new LinearLayout(this);
#       both.setOrientation(LinearLayout.VERTICAL);
#       screen = new SurfaceView(this);
#       screen.getHolder().addCallback(this);
#       screen.setOnClickListener(this);
#       both.addView(screen, new LinearLayout.LayoutParams(-1, 0, 1));
#       photo = new ImageView(this);
#       both.addView(photo, new LinearLayout.LayoutParams(-1, 0, 1));
#       setContentView(both);
#     }
#
#     @Override protected void onResume() {
#       super.onResume();
#       resumed = true;
#       if (checkSelfPermission(CAMERA) == PackageManager.PERMISSION_GRANTED) open();
#       else if (!asked) {
#         asked = true;
#         requestPermissions(new String[] {CAMERA}, 7);
#       } else say("caméra refusée");
#     }
#
#     @Override protected void onPause() {
#       super.onPause();
#       resumed = false;
#       lost("caméra rendue");
#     }
#
#     @Override public void surfaceCreated(SurfaceHolder holder) { ready = true; open(); }
#     @Override public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {}
#     @Override public void surfaceDestroyed(SurfaceHolder holder) { ready = false; }
#
#     // Once the window is there, the application in front and the permission given.
#     private void open() {
#       if (!ready || !resumed || reader != null || checkSelfPermission(CAMERA) != PackageManager.PERMISSION_GRANTED) return;
#       try {
#         CameraManager cameras = getSystemService(CameraManager.class);
#         String[] ids = cameras.getCameraIdList();
#         if (ids.length == 0) {
#           say("aucune caméra");
#           return;
#         }
#         reader = ImageReader.newInstance(640, 480, ImageFormat.JPEG, 2);
#         reader.setOnImageAvailableListener(this, null);
#         cameras.openCamera(ids[0], new Opening(this), null);
#       } catch (Exception e) {
#         lost("ouverture refusée : " + e.getClass().getSimpleName());
#       }
#     }
#
#     void opened(CameraDevice opened) {
#       if (!resumed) {
#         opened.close();
#         return;
#       }
#       camera = opened;
#       try {
#         camera.createCaptureSession(Arrays.asList(screen.getHolder().getSurface(), reader.getSurface()), new Preview(this), null);
#       } catch (Exception e) {
#         lost("session impossible");
#       }
#     }
#
#     void preview(CameraCaptureSession configured) {
#       session = configured;
#       if (request(CameraDevice.TEMPLATE_PREVIEW, screen.getHolder().getSurface())) say("aperçu");
#     }
#
#     private boolean request(int template, Surface target) {
#       try {
#         CaptureRequest.Builder b = camera.createCaptureRequest(template);
#         b.addTarget(target);
#         if (template == CameraDevice.TEMPLATE_PREVIEW) session.setRepeatingRequest(b.build(), null, null);
#         else session.capture(b.build(), null, null);
#         return true;
#       } catch (Exception e) {  // lost in the meantime
#         return false;
#       }
#     }
#
#     @Override public void onClick(View v) {
#       if (session != null) request(CameraDevice.TEMPLATE_STILL_CAPTURE, reader.getSurface());
#     }
#
#     // As the sensor sees it: this one says nothing of its orientation (JPEG_ORIENTATION).
#     @Override public void onImageAvailable(ImageReader r) {
#       Image image = r.acquireNextImage();
#       ByteBuffer data = image.getPlanes()[0].getBuffer();
#       byte[] jpeg = new byte[data.remaining()];
#       data.get(jpeg);
#       image.close();
#       photo.setImageBitmap(BitmapFactory.decodeByteArray(jpeg, 0, jpeg.length));
#       say("photo");
#     }
#
#     // Closes all; says why when something was open.
#     void lost(String why) {
#       if (reader == null) return;
#       if (camera != null) camera.close();
#       reader.close();
#       camera = null;
#       session = null;
#       reader = null;
#       say(why);
#     }
#
#     private void say(String what) { System.out.println("appareil photo : " + what); }
#   }

.class public Lcom/anyandroid/samples/camera/MainActivity;
.super Landroid/app/Activity;
.implements Landroid/view/SurfaceHolder$Callback;
.implements Landroid/view/View$OnClickListener;
.implements Landroid/media/ImageReader$OnImageAvailableListener;
.source "MainActivity.java"

.field private screen:Landroid/view/SurfaceView;
.field private photo:Landroid/widget/ImageView;
.field private reader:Landroid/media/ImageReader;
.field private camera:Landroid/hardware/camera2/CameraDevice;
.field private session:Landroid/hardware/camera2/CameraCaptureSession;
.field private asked:Z
.field private resumed:Z
.field private ready:Z

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method

.method protected onCreate(Landroid/os/Bundle;)V
    .registers 8
    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V
    new-instance v0, Landroid/widget/LinearLayout;
    invoke-direct {v0, p0}, Landroid/widget/LinearLayout;-><init>(Landroid/content/Context;)V
    const/4 v1, 0x1
    invoke-virtual {v0, v1}, Landroid/widget/LinearLayout;->setOrientation(I)V
    const/4 v3, -0x1
    const/4 v4, 0x0
    const/high16 v5, 0x3f800000
    new-instance v1, Landroid/view/SurfaceView;
    invoke-direct {v1, p0}, Landroid/view/SurfaceView;-><init>(Landroid/content/Context;)V
    iput-object v1, p0, Lcom/anyandroid/samples/camera/MainActivity;->screen:Landroid/view/SurfaceView;
    invoke-virtual {v1}, Landroid/view/SurfaceView;->getHolder()Landroid/view/SurfaceHolder;
    move-result-object v2
    invoke-interface {v2, p0}, Landroid/view/SurfaceHolder;->addCallback(Landroid/view/SurfaceHolder$Callback;)V
    invoke-virtual {v1, p0}, Landroid/view/SurfaceView;->setOnClickListener(Landroid/view/View$OnClickListener;)V
    new-instance v2, Landroid/widget/LinearLayout$LayoutParams;
    invoke-direct {v2, v3, v4, v5}, Landroid/widget/LinearLayout$LayoutParams;-><init>(IIF)V
    invoke-virtual {v0, v1, v2}, Landroid/widget/LinearLayout;->addView(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V
    new-instance v1, Landroid/widget/ImageView;
    invoke-direct {v1, p0}, Landroid/widget/ImageView;-><init>(Landroid/content/Context;)V
    iput-object v1, p0, Lcom/anyandroid/samples/camera/MainActivity;->photo:Landroid/widget/ImageView;
    new-instance v2, Landroid/widget/LinearLayout$LayoutParams;
    invoke-direct {v2, v3, v4, v5}, Landroid/widget/LinearLayout$LayoutParams;-><init>(IIF)V
    invoke-virtual {v0, v1, v2}, Landroid/widget/LinearLayout;->addView(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/camera/MainActivity;->setContentView(Landroid/view/View;)V
    return-void
.end method

.method private allowed()Z
    .registers 2
    const-string v0, "android.permission.CAMERA"
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/camera/MainActivity;->checkSelfPermission(Ljava/lang/String;)I
    move-result v0
    if-nez v0, :no
    const/4 v0, 0x1
    return v0
    :no
    const/4 v0, 0x0
    return v0
.end method

.method protected onResume()V
    .registers 5
    invoke-super {p0}, Landroid/app/Activity;->onResume()V
    const/4 v1, 0x1
    iput-boolean v1, p0, Lcom/anyandroid/samples/camera/MainActivity;->resumed:Z
    invoke-direct {p0}, Lcom/anyandroid/samples/camera/MainActivity;->allowed()Z
    move-result v0
    if-eqz v0, :missing
    invoke-direct {p0}, Lcom/anyandroid/samples/camera/MainActivity;->open()V
    return-void
    :missing
    iget-boolean v0, p0, Lcom/anyandroid/samples/camera/MainActivity;->asked:Z
    if-nez v0, :refused
    iput-boolean v1, p0, Lcom/anyandroid/samples/camera/MainActivity;->asked:Z
    new-array v2, v1, [Ljava/lang/String;
    const/4 v0, 0x0
    const-string v3, "android.permission.CAMERA"
    aput-object v3, v2, v0
    const/4 v0, 0x7
    invoke-virtual {p0, v2, v0}, Lcom/anyandroid/samples/camera/MainActivity;->requestPermissions([Ljava/lang/String;I)V
    return-void
    :refused
    const-string v0, "caméra refusée"
    invoke-direct {p0, v0}, Lcom/anyandroid/samples/camera/MainActivity;->say(Ljava/lang/String;)V
    return-void
.end method

.method protected onPause()V
    .registers 2
    invoke-super {p0}, Landroid/app/Activity;->onPause()V
    const/4 v0, 0x0
    iput-boolean v0, p0, Lcom/anyandroid/samples/camera/MainActivity;->resumed:Z
    const-string v0, "caméra rendue"
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/camera/MainActivity;->lost(Ljava/lang/String;)V
    return-void
.end method

.method public surfaceCreated(Landroid/view/SurfaceHolder;)V
    .registers 3
    const/4 v0, 0x1
    iput-boolean v0, p0, Lcom/anyandroid/samples/camera/MainActivity;->ready:Z
    invoke-direct {p0}, Lcom/anyandroid/samples/camera/MainActivity;->open()V
    return-void
.end method

.method public surfaceChanged(Landroid/view/SurfaceHolder;III)V
    .registers 5
    return-void
.end method

.method public surfaceDestroyed(Landroid/view/SurfaceHolder;)V
    .registers 3
    const/4 v0, 0x0
    iput-boolean v0, p0, Lcom/anyandroid/samples/camera/MainActivity;->ready:Z
    return-void
.end method

.method private open()V
    .registers 8
    iget-boolean v0, p0, Lcom/anyandroid/samples/camera/MainActivity;->ready:Z
    if-eqz v0, :done
    iget-boolean v0, p0, Lcom/anyandroid/samples/camera/MainActivity;->resumed:Z
    if-eqz v0, :done
    iget-object v0, p0, Lcom/anyandroid/samples/camera/MainActivity;->reader:Landroid/media/ImageReader;
    if-nez v0, :done
    invoke-direct {p0}, Lcom/anyandroid/samples/camera/MainActivity;->allowed()Z
    move-result v0
    if-eqz v0, :done
    const/4 v6, 0x0
    :try_start
    const-string v0, "camera"
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/camera/MainActivity;->getSystemService(Ljava/lang/String;)Ljava/lang/Object;
    move-result-object v0
    check-cast v0, Landroid/hardware/camera2/CameraManager;
    invoke-virtual {v0}, Landroid/hardware/camera2/CameraManager;->getCameraIdList()[Ljava/lang/String;
    move-result-object v1
    array-length v2, v1
    if-nez v2, :some
    const-string v0, "aucune caméra"
    invoke-direct {p0, v0}, Lcom/anyandroid/samples/camera/MainActivity;->say(Ljava/lang/String;)V
    return-void
    :some
    const/16 v2, 0x280
    const/16 v3, 0x1e0
    const/16 v4, 0x100
    const/4 v5, 0x2
    invoke-static {v2, v3, v4, v5}, Landroid/media/ImageReader;->newInstance(IIII)Landroid/media/ImageReader;
    move-result-object v2
    iput-object v2, p0, Lcom/anyandroid/samples/camera/MainActivity;->reader:Landroid/media/ImageReader;
    invoke-virtual {v2, p0, v6}, Landroid/media/ImageReader;->setOnImageAvailableListener(Landroid/media/ImageReader$OnImageAvailableListener;Landroid/os/Handler;)V
    const/4 v2, 0x0
    aget-object v1, v1, v2
    new-instance v2, Lcom/anyandroid/samples/camera/Opening;
    invoke-direct {v2, p0}, Lcom/anyandroid/samples/camera/Opening;-><init>(Lcom/anyandroid/samples/camera/MainActivity;)V
    invoke-virtual {v0, v1, v2, v6}, Landroid/hardware/camera2/CameraManager;->openCamera(Ljava/lang/String;Landroid/hardware/camera2/CameraDevice$StateCallback;Landroid/os/Handler;)V
    :try_end
    .catch Ljava/lang/Exception; {:try_start .. :try_end} :refused
    :done
    return-void
    :refused
    move-exception v0
    new-instance v1, Ljava/lang/StringBuilder;
    const-string v2, "ouverture refusée : "
    invoke-direct {v1, v2}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-virtual {v0}, Ljava/lang/Object;->getClass()Ljava/lang/Class;
    move-result-object v0
    invoke-virtual {v0}, Ljava/lang/Class;->getSimpleName()Ljava/lang/String;
    move-result-object v0
    invoke-virtual {v1, v0}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v0
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/camera/MainActivity;->lost(Ljava/lang/String;)V
    return-void
.end method

.method private window()Landroid/view/Surface;
    .registers 2
    iget-object v0, p0, Lcom/anyandroid/samples/camera/MainActivity;->screen:Landroid/view/SurfaceView;
    invoke-virtual {v0}, Landroid/view/SurfaceView;->getHolder()Landroid/view/SurfaceHolder;
    move-result-object v0
    invoke-interface {v0}, Landroid/view/SurfaceHolder;->getSurface()Landroid/view/Surface;
    move-result-object v0
    return-object v0
.end method

.method opened(Landroid/hardware/camera2/CameraDevice;)V
    .registers 7
    iget-boolean v0, p0, Lcom/anyandroid/samples/camera/MainActivity;->resumed:Z
    if-nez v0, :kept
    invoke-virtual {p1}, Landroid/hardware/camera2/CameraDevice;->close()V
    return-void
    :kept
    iput-object p1, p0, Lcom/anyandroid/samples/camera/MainActivity;->camera:Landroid/hardware/camera2/CameraDevice;
    :try_start
    const/4 v0, 0x2
    new-array v0, v0, [Landroid/view/Surface;
    const/4 v1, 0x0
    invoke-direct {p0}, Lcom/anyandroid/samples/camera/MainActivity;->window()Landroid/view/Surface;
    move-result-object v2
    aput-object v2, v0, v1
    const/4 v1, 0x1
    iget-object v2, p0, Lcom/anyandroid/samples/camera/MainActivity;->reader:Landroid/media/ImageReader;
    invoke-virtual {v2}, Landroid/media/ImageReader;->getSurface()Landroid/view/Surface;
    move-result-object v2
    aput-object v2, v0, v1
    invoke-static {v0}, Ljava/util/Arrays;->asList([Ljava/lang/Object;)Ljava/util/List;
    move-result-object v0
    new-instance v1, Lcom/anyandroid/samples/camera/Preview;
    invoke-direct {v1, p0}, Lcom/anyandroid/samples/camera/Preview;-><init>(Lcom/anyandroid/samples/camera/MainActivity;)V
    const/4 v2, 0x0
    invoke-virtual {p1, v0, v1, v2}, Landroid/hardware/camera2/CameraDevice;->createCaptureSession(Ljava/util/List;Landroid/hardware/camera2/CameraCaptureSession$StateCallback;Landroid/os/Handler;)V
    :try_end
    .catch Ljava/lang/Exception; {:try_start .. :try_end} :refused
    return-void
    :refused
    move-exception v0
    const-string v0, "session impossible"
    invoke-virtual {p0, v0}, Lcom/anyandroid/samples/camera/MainActivity;->lost(Ljava/lang/String;)V
    return-void
.end method

.method preview(Landroid/hardware/camera2/CameraCaptureSession;)V
    .registers 4
    iput-object p1, p0, Lcom/anyandroid/samples/camera/MainActivity;->session:Landroid/hardware/camera2/CameraCaptureSession;
    const/4 v0, 0x1
    invoke-direct {p0}, Lcom/anyandroid/samples/camera/MainActivity;->window()Landroid/view/Surface;
    move-result-object v1
    invoke-direct {p0, v0, v1}, Lcom/anyandroid/samples/camera/MainActivity;->request(ILandroid/view/Surface;)Z
    move-result v0
    if-eqz v0, :done
    const-string v0, "aperçu"
    invoke-direct {p0, v0}, Lcom/anyandroid/samples/camera/MainActivity;->say(Ljava/lang/String;)V
    :done
    return-void
.end method

.method private request(ILandroid/view/Surface;)Z
    .registers 7
    const/4 v3, 0x0
    :try_start
    iget-object v0, p0, Lcom/anyandroid/samples/camera/MainActivity;->camera:Landroid/hardware/camera2/CameraDevice;
    invoke-virtual {v0, p1}, Landroid/hardware/camera2/CameraDevice;->createCaptureRequest(I)Landroid/hardware/camera2/CaptureRequest$Builder;
    move-result-object v0
    invoke-virtual {v0, p2}, Landroid/hardware/camera2/CaptureRequest$Builder;->addTarget(Landroid/view/Surface;)V
    invoke-virtual {v0}, Landroid/hardware/camera2/CaptureRequest$Builder;->build()Landroid/hardware/camera2/CaptureRequest;
    move-result-object v0
    iget-object v1, p0, Lcom/anyandroid/samples/camera/MainActivity;->session:Landroid/hardware/camera2/CameraCaptureSession;
    const/4 v2, 0x1
    if-ne p1, v2, :once
    invoke-virtual {v1, v0, v3, v3}, Landroid/hardware/camera2/CameraCaptureSession;->setRepeatingRequest(Landroid/hardware/camera2/CaptureRequest;Landroid/hardware/camera2/CameraCaptureSession$CaptureCallback;Landroid/os/Handler;)I
    return v2
    :once
    invoke-virtual {v1, v0, v3, v3}, Landroid/hardware/camera2/CameraCaptureSession;->capture(Landroid/hardware/camera2/CaptureRequest;Landroid/hardware/camera2/CameraCaptureSession$CaptureCallback;Landroid/os/Handler;)I
    return v2
    :try_end
    .catch Ljava/lang/Exception; {:try_start .. :try_end} :lost
    :lost
    move-exception v0
    const/4 v0, 0x0
    return v0
.end method

.method public onClick(Landroid/view/View;)V
    .registers 4
    iget-object v0, p0, Lcom/anyandroid/samples/camera/MainActivity;->session:Landroid/hardware/camera2/CameraCaptureSession;
    if-eqz v0, :done
    const/4 v0, 0x2
    iget-object v1, p0, Lcom/anyandroid/samples/camera/MainActivity;->reader:Landroid/media/ImageReader;
    invoke-virtual {v1}, Landroid/media/ImageReader;->getSurface()Landroid/view/Surface;
    move-result-object v1
    invoke-direct {p0, v0, v1}, Lcom/anyandroid/samples/camera/MainActivity;->request(ILandroid/view/Surface;)Z
    :done
    return-void
.end method

.method public onImageAvailable(Landroid/media/ImageReader;)V
    .registers 6
    invoke-virtual {p1}, Landroid/media/ImageReader;->acquireNextImage()Landroid/media/Image;
    move-result-object v0
    invoke-virtual {v0}, Landroid/media/Image;->getPlanes()[Landroid/media/Image$Plane;
    move-result-object v1
    const/4 v3, 0x0
    aget-object v1, v1, v3
    invoke-virtual {v1}, Landroid/media/Image$Plane;->getBuffer()Ljava/nio/ByteBuffer;
    move-result-object v1
    invoke-virtual {v1}, Ljava/nio/ByteBuffer;->remaining()I
    move-result v2
    new-array v2, v2, [B
    invoke-virtual {v1, v2}, Ljava/nio/ByteBuffer;->get([B)Ljava/nio/ByteBuffer;
    invoke-virtual {v0}, Landroid/media/Image;->close()V
    array-length v0, v2
    invoke-static {v2, v3, v0}, Landroid/graphics/BitmapFactory;->decodeByteArray([BII)Landroid/graphics/Bitmap;
    move-result-object v0
    iget-object v1, p0, Lcom/anyandroid/samples/camera/MainActivity;->photo:Landroid/widget/ImageView;
    invoke-virtual {v1, v0}, Landroid/widget/ImageView;->setImageBitmap(Landroid/graphics/Bitmap;)V
    const-string v0, "photo"
    invoke-direct {p0, v0}, Lcom/anyandroid/samples/camera/MainActivity;->say(Ljava/lang/String;)V
    return-void
.end method

.method lost(Ljava/lang/String;)V
    .registers 5
    iget-object v0, p0, Lcom/anyandroid/samples/camera/MainActivity;->reader:Landroid/media/ImageReader;
    if-eqz v0, :done
    iget-object v1, p0, Lcom/anyandroid/samples/camera/MainActivity;->camera:Landroid/hardware/camera2/CameraDevice;
    if-eqz v1, :closed
    invoke-virtual {v1}, Landroid/hardware/camera2/CameraDevice;->close()V
    :closed
    invoke-virtual {v0}, Landroid/media/ImageReader;->close()V
    const/4 v2, 0x0
    iput-object v2, p0, Lcom/anyandroid/samples/camera/MainActivity;->camera:Landroid/hardware/camera2/CameraDevice;
    iput-object v2, p0, Lcom/anyandroid/samples/camera/MainActivity;->session:Landroid/hardware/camera2/CameraCaptureSession;
    iput-object v2, p0, Lcom/anyandroid/samples/camera/MainActivity;->reader:Landroid/media/ImageReader;
    invoke-direct {p0, p1}, Lcom/anyandroid/samples/camera/MainActivity;->say(Ljava/lang/String;)V
    :done
    return-void
.end method

.method private say(Ljava/lang/String;)V
    .registers 5
    sget-object v0, Ljava/lang/System;->out:Ljava/io/PrintStream;
    new-instance v1, Ljava/lang/StringBuilder;
    const-string v2, "appareil photo : "
    invoke-direct {v1, v2}, Ljava/lang/StringBuilder;-><init>(Ljava/lang/String;)V
    invoke-virtual {v1, p1}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-result-object v1
    invoke-virtual {v0, v1}, Ljava/io/PrintStream;->println(Ljava/lang/String;)V
    return-void
.end method
