package aa.host;

import android.content.Context;
import android.graphics.BitmapFactory;
import android.graphics.SurfaceTexture;
import android.hardware.Camera;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraDevice;
import android.media.CamcorderProfile;
import android.media.MediaRecorder;
import android.os.Handler;
import android.view.Surface;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * Films of the camera by MediaRecorder (e2e process-camera-film), in the process of platform-demo, on a pattern of four
 * colours, with the sound of a sine: the application's camera, unlocked, with a CamcorderProfile and a photograph meanwhile;
 * one the recorder opens itself; in fast motion; from Camera2. Each file is read back, its pictures and its sound.
 */
public final class CameraFilmProbe {
  private CameraFilmProbe() {}

  private static final int CAMCORDER = 5, CAMERA = 1, SURFACE = 2, MPEG_4 = 2, MAX_DURATION = 800, H264 = 2, QUALITY_480P = 4, RECORD = 3;
  private static final long PATIENCE_S = 60;

  public static Object run(Object app) {
    return CameraLossProbe.start(() -> {
      if (!MediaRecorderProbe.encoders()) return;
      check((Context) app);
    });
  }

  /** Every picture of the film has the colours of the pattern; how long it lasts, and whether they come at a steady pace. */
  private static String film(String file, int track, long[] lastUs, int[] count) throws Exception {
    String[] seen = {null};
    long[] last = {-1};
    count[0] = 0;
    MediaEncoderProbe.decode(file, track, (codec, index, info) -> {
      String now = CameraCaptureProbe.yuv(codec.getOutputImage(index));
      if (seen[0] == null) seen[0] = now;
      if (!now.equals(seen[0])) seen[0] = "changeante : " + seen[0] + " puis " + now;
      if (info.presentationTimeUs <= last[0]) seen[0] = "sans ordre";
      last[0] = info.presentationTimeUs;
      count[0]++;
    });
    lastUs[0] = last[0];
    return seen[0];
  }

  /** Films until the recorder says that the length it was given is reached. */
  private static void record(MediaRecorder r, MediaRecorderProbe.Infos infos) throws Exception {
    infos.told.clear();
    r.start();
    reached(infos);
    r.stop();
  }

  private static void reached(MediaRecorderProbe.Infos infos) throws Exception {
    long until = System.nanoTime() + PATIENCE_S * 1_000_000_000;
    while (!infos.has(MAX_DURATION)) {
      if (System.nanoTime() > until) throw new IllegalStateException("le film n'avance pas : " + infos.all());
      Thread.sleep(10);
    }
  }

  private static void check(Context context) throws Exception {
    MediaRecorderProbe.context = context;
    String pkg = (String) Reflect.call(context, "getPackageName");
    ProcessLauncher.permissionFromProbe(pkg, CameraProbe.CAMERA, true);
    ProcessLauncher.permissionFromProbe(pkg, "android.permission.RECORD_AUDIO", true);
    SurfaceTexture texture = new SurfaceTexture(false);
    MediaRecorderProbe.Infos infos = new MediaRecorderProbe.Infos();
    long[] last = {0};
    int[] count = {0};

    Camera camera = Camera.open(0);
    camera.setPreviewTexture(texture);
    camera.startPreview();
    CamcorderProfile profile = CamcorderProfile.get(QUALITY_480P);
    MediaRecorder r = MediaRecorderProbe.recorder(infos);
    String file = MediaRecorderProbe.path("camera.mp4");
    prepare(r, camera, profile, file);
    CameraProbe.say("film sans l'avoir déverrouillée : " + CameraProbe.attempt(r::start));
    r.reset();
    camera.unlock();
    prepare(r, camera, profile, file);
    r.start();
    LinkedBlockingQueue<byte[]> photos = new LinkedBlockingQueue<>();
    camera.takePicture(null, null, null, (data, c) -> photos.add(data));  // the camera is the application's again
    byte[] jpeg = photos.poll(PATIENCE_S, TimeUnit.SECONDS);
    CameraProbe.say("photo pendant le film : "
        + CameraCaptureProbe.bitmap(BitmapFactory.decodeByteArray(jpeg, 0, jpeg.length, null)));
    reached(infos);
    r.stop();
    String seen = film(file, 0, last, count);
    CameraProbe.say("film : profil " + profile.videoFrameWidth + "x" + profile.videoFrameHeight + " à " + profile.videoFrameRate
        + " ; " + MediaRecorderProbe.tracks(file) + " ; " + seen + " ; durée tenue " + (last[0] > 1_000_000 && last[0] < 1_700_000)
        + ", assez d'images " + (count[0] * 1_000_000L > 10 * last[0]) + " ; " + MediaRecorderProbe.heard(file, 1, new long[1]));
    LinkedBlockingQueue<Integer> frames = new LinkedBlockingQueue<>();
    camera.setOneShotPreviewCallback((data, c) -> frames.add(data.length));
    CameraProbe.say("après le film : l'aperçu continue, " + frames.poll(PATIENCE_S, TimeUnit.SECONDS) + " octets");
    camera.release();

    // No setCamera: the recorder opens the camera; without a preview, it has none to record.
    r.reset();
    String own = MediaRecorderProbe.path("seule.mp4");
    silent(r, own);
    r.prepare();
    CameraProbe.say("sans aperçu : " + CameraProbe.attempt(r::start));
    r.reset();
    silent(r, own);
    Surface shown = new Surface(texture);
    r.setPreviewDisplay(shown);
    r.prepare();
    record(r, infos);
    CameraProbe.say("caméra de l'enregistreur : " + MediaRecorderProbe.tracks(own) + " ; " + film(own, 0, last, count)
        + " ; rendue " + CameraProbe.attempt(() -> Camera.open(0).release()));

    // Five pictures a second, played at thirty.
    r.reset();
    String fast = MediaRecorderProbe.path("acceleree.mp4");
    silent(r, fast);
    r.setVideoFrameRate(30);
    r.setCaptureRate(5);
    r.setPreviewDisplay(shown);
    r.setMaxDuration(200);
    r.prepare();
    record(r, infos);
    seen = film(fast, 0, last, count);
    long step = count[0] < 2 ? 0 : last[0] / (count[0] - 1);
    CameraProbe.say("accélérée : " + seen + " ; plusieurs images " + (count[0] >= 4) + ", trente par seconde "
        + (step > 25_000 && step < 45_000 ? "oui" : step + " µs, " + count[0]));

    // Camera2, to the surface of the recorder.
    r.reset();
    r.setVideoSource(SURFACE);
    String two = MediaRecorderProbe.path("camera2.mp4");
    rest(r, two);
    r.prepare();
    Surface input = r.getSurface();
    Handler handler = CameraLossProbe.handler();
    CameraDevice device = CameraCaptureProbe.open(context, handler);
    CameraCaptureSession session = CameraCaptureProbe.session(device, handler, input, shown);
    session.setRepeatingRequest(CameraCaptureProbe.request(device, RECORD, input, shown).build(), null, handler);
    record(r, infos);
    device.close();
    CameraProbe.say("Camera2 : " + MediaRecorderProbe.tracks(two) + " ; " + film(two, 0, last, count));
    r.release();
    input.release();
    shown.release();
    texture.release();
  }

  private static void prepare(MediaRecorder r, Camera camera, CamcorderProfile profile, String file) throws Exception {
    r.setCamera(camera);
    r.setAudioSource(CAMCORDER);
    r.setVideoSource(CAMERA);
    r.setProfile(profile);
    r.setMaxDuration(1200);
    r.setOrientationHint(90);
    r.setOutputFile(file);
    r.prepare();
  }

  private static void silent(MediaRecorder r, String file) {
    r.setVideoSource(CAMERA);
    rest(r, file);
  }

  private static void rest(MediaRecorder r, String file) {
    r.setOutputFormat(MPEG_4);
    r.setVideoEncoder(H264);
    r.setVideoSize(640, 480);
    r.setVideoEncodingBitRate(2000000);
    r.setMaxDuration(1200);
    r.setOrientationHint(90);
    r.setOutputFile(file);
  }
}
