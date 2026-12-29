package aa.host;

import android.hardware.camera2.impl.CameraMetadataNative;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;

/** The values of a CameraMetadataNative by the names of their tags ("android.jpeg.orientation"), of camera_metadata_tags.h. */
public final class CameraTags {
  private CameraTags() {}

  private static ByteBuffer room(int bytes) {
    return ByteBuffer.allocate(bytes).order(ByteOrder.nativeOrder());
  }

  private static void write(CameraMetadataNative m, String name, ByteBuffer values) {
    m.writeValues(CameraMetadataNative.getTag(name), values.array());
  }

  /** Bytes, enumerations and booleans. */
  public static void bytes(CameraMetadataNative m, String name, int... values) {
    ByteBuffer b = room(values.length);
    for (int v : values) b.put((byte) v);
    write(m, name, b);
  }

  /** Also rationals: a numerator, a denominator. */
  public static void ints(CameraMetadataNative m, String name, int... values) {
    ByteBuffer b = room(4 * values.length);
    for (int v : values) b.putInt(v);
    write(m, name, b);
  }

  public static void longs(CameraMetadataNative m, String name, long... values) {
    ByteBuffer b = room(8 * values.length);
    for (long v : values) b.putLong(v);
    write(m, name, b);
  }

  public static void floats(CameraMetadataNative m, String name, float... values) {
    ByteBuffer b = room(4 * values.length);
    for (float v : values) b.putFloat(v);
    write(m, name, b);
  }

  static void doubles(CameraMetadataNative m, String name, double... values) {
    ByteBuffer b = room(8 * values.length);
    for (double v : values) b.putDouble(v);
    write(m, name, b);
  }

  /** Copied as they are; the target loses what the source has not. */
  static void copy(CameraMetadataNative from, CameraMetadataNative to, String name) {
    int tag = CameraMetadataNative.getTag(name);
    to.writeValues(tag, from.readValues(tag));
  }

  private static ByteBuffer read(CameraMetadataNative m, String name, int bytes) {
    byte[] values = m.readValues(CameraMetadataNative.getTag(name));
    return values == null || values.length < bytes ? null : ByteBuffer.wrap(values).order(ByteOrder.nativeOrder());
  }

  static int getByte(CameraMetadataNative m, String name, int otherwise) {
    ByteBuffer b = read(m, name, 1);
    return b == null ? otherwise : b.get() & 0xFF;
  }

  static int getInt(CameraMetadataNative m, String name, int otherwise) {
    ByteBuffer b = read(m, name, 4);
    return b == null ? otherwise : b.getInt();
  }

  static float getFloat(CameraMetadataNative m, String name, float otherwise) {
    ByteBuffer b = read(m, name, 4);
    return b == null ? otherwise : b.getFloat();
  }

  static long getLong(CameraMetadataNative m, String name, long otherwise) {
    ByteBuffer b = read(m, name, 8);
    return b == null ? otherwise : b.getLong();
  }

  /** `count` of them, or null. */
  public static int[] getInts(CameraMetadataNative m, String name, int count) {
    ByteBuffer b = read(m, name, 4 * count);
    if (b == null) return null;
    int[] out = new int[count];
    for (int i = 0; i < count; i++) out[i] = b.getInt();
    return out;
  }

  /** All of them. */
  static int[] getInts(CameraMetadataNative m, String name) {
    byte[] values = m.readValues(CameraMetadataNative.getTag(name));
    return getInts(m, name, values == null ? 0 : values.length / 4);
  }

  static double[] getDoubles(CameraMetadataNative m, String name, int count) {
    ByteBuffer b = read(m, name, 8 * count);
    if (b == null) return null;
    double[] out = new double[count];
    for (int i = 0; i < count; i++) out[i] = b.getDouble();
    return out;
  }

  static byte[] getBytes(CameraMetadataNative m, String name) {
    return m.readValues(CameraMetadataNative.getTag(name));
  }
}
