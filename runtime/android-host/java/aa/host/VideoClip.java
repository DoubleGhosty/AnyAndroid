package aa.host;

import android.media.MediaCodecList;
import android.media.MediaFormat;
import java.util.ArrayList;
import java.util.List;

/**
 * The H.264 clip of SurfaceTextureProbe and VideoProbe, as an extractor would hand it over: three
 * pictures of 96x64 at 10 per second, black, then grey, yellow, cyan and magenta, then red, green,
 * blue and white (top left, top right, bottom left, bottom right), marked BT.709, limited range.
 * Made by FFmpeg (libx264, constrained baseline, qp 4, access unit delimiters).
 */
final class VideoClip {
  private VideoClip() {}

  static final int WIDTH = 96, HEIGHT = 64;

  private static final String H264 =
      "AAAAAQkQAAAAAWdCwAraGJsBagICAoAAAAMAgAAACgeJE1AAAAABaM4BbLIAAAFliIQ6///D0UAAU9/fffffXXXXXXXXXXXXXXXX"
          + "XXgAAAABCTAAAAFBmiKicUAAQH8T4nxuKAANv0cAAYc44AAhNYnxPj+IpCAE6wbOWVnLwOAAQBSpYcAAgClS51zrj3iAAFQRCACZ"
          + "YHAANgGCZYcAA2AYJl4HAEITLDgCEJlzrnXH4oAAvPREAARtEIAQABfLRVOWVTl+HAAIAhUsOAAQBCpfxC4hc0Q//sFcUAATz/EA"
          + "ALgADvwhAQABZEQcAA6AOFyw4AB0AcLl+HABCrlhwAQq5fxC4hc/n8/j3oil+ITIhMzrnXAAAAABCTAAAAFBmkKjcUAAX/44AAjr"
          + "xwABhyxPifgJkAgA2KAAIK8UAAQV4oAAgrxQABBXigACCvFAAEFeKAAIK8UAAQV4oAAgrxQABBXigACCvFAAEFeKAAIK8UAAQV4o"
          + "AAgrxQABBXiQABh5QgCAAIPiBkpZSUvwOAAh3yw4ACHfL+JXErj+IAAhEIAEVYHAAJgQTLDgAEwIJl4HAAJA5ksOAASBzJc651x7"
          + "xAEiEABEWBwBEbLDgCI2XgcAEMXLDgAhi5c651x+KAAJ38QABAAGZxCAEAAYe0HAAJgUTLDgAEwKJl+HAAIAhUsOAAQBCpfxC4hc"
          + "0Q//oFcUAAT/vECAAMLKEAAKgACDgg4ExpYcCY0vw4AB8AKFyw4AB8AKFy/iFxC5/P5/O+fz+A==";

  /** The access units, each beginning with its delimiter (the first one holds the parameter sets). */
  static List<byte[]> accessUnits() {
    byte[] all = java.util.Base64.getDecoder().decode(H264);
    List<byte[]> units = new ArrayList<>();
    int start = 0;
    for (int i = 4; i + 5 <= all.length; ++i) {
      if (all[i] == 0 && all[i + 1] == 0 && all[i + 2] == 0 && all[i + 3] == 1 && (all[i + 4] & 0x1F) == 9) {
        units.add(java.util.Arrays.copyOfRange(all, start, i));
        start = i;
      }
    }
    units.add(java.util.Arrays.copyOfRange(all, start, all.length));
    return units;
  }

  static MediaFormat format() {
    return MediaFormat.createVideoFormat("video/avc", WIDTH, HEIGHT);
  }

  /** Whether this Windows decodes H.264 (Media Foundation). */
  static boolean decoderAvailable() {
    return new MediaCodecList(0).findDecoderForFormat(format()) != null;
  }

  /** The size, format and colours of a decoder's output. */
  static String describe(MediaFormat f) {
    return f.getInteger("width") + "x" + f.getInteger("height") + ", format 0x" + Integer.toHexString(f.getInteger("color-format"))
        + ", couleurs " + f.getInteger("color-standard") + " " + f.getInteger("color-range") + " " + f.getInteger("color-transfer");
  }
}
