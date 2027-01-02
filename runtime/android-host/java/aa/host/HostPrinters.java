package aa.host;

/**
 * The printers of the PC (runtime/framework-bridge/host_printers.h): where the print service of the device (apps/print) sends its
 * documents, as pictures, page after page, by bands.
 */
public final class HostPrinters {
  /** PrintAttributes.DUPLEX_MODE_*. */
  public static final int ONE_SIDE = 1, LONG_EDGE = 2, SHORT_EDGE = 4;

  public static final class Paper {
    /** For {@link Ticket}. */
    public final int id;
    public final String name;
    /** In thousandths of an inch, upright. */
    public final int width, height;

    Paper(int id, String name, int width, int height) {
      this.id = id;
      this.name = name;
      this.width = width;
      this.height = height;
    }
  }

  public static final class Printer {
    public final String name;
    public final boolean isDefault;

    Printer(String name, boolean isDefault) {
      this.name = name;
      this.isDefault = isDefault;
    }
  }

  /** What the driver of a printer says it can do. */
  public static final class Details {
    /** PrinterInfo.STATUS_*. */
    public final int state;
    public final String description;
    public final boolean color, usuallyColor;
    /** Those it has, together, and the usual one. */
    public final int duplex, usualDuplex;
    public final int maxCopies;
    /** Where it cannot print, in thousandths of an inch, upright. */
    public final int left, top, right, bottom;
    public final Paper[] papers;
    public final int usualPaper;
    /** Dots per inch, x then y of each. */
    public final int[] resolutions;
    /** Its place among them, in pairs. */
    public final int usualResolution;

    Details(int[] n, String[] text) {
      state = n[0];
      color = n[1] != 0;
      usuallyColor = n[2] != 0;
      duplex = n[3];
      usualDuplex = n[4];
      maxCopies = n[5];
      left = n[6];
      top = n[7];
      right = n[8];
      bottom = n[9];
      usualPaper = n[10];
      papers = new Paper[n[11]];
      int at = 12;
      for (int i = 0; i < papers.length; i++, at += 3) papers[i] = new Paper(n[at], text[i + 1], n[at + 1], n[at + 2]);
      usualResolution = n[at++];
      resolutions = java.util.Arrays.copyOfRange(n, at, n.length);
      description = text[0];
    }
  }

  /** What to print on, and how. */
  public static final class Ticket {
    public String printer, title;
    /** Where a driver that writes a file puts it; empty for what the printer does itself. */
    public String file = "";
    public int paper;
    public boolean landscape, color;
    public int dotsX, dotsY;
    public int duplex = ONE_SIDE, copies = 1;
  }

  /** A document on its way, for one thread at a time. What is closed without being finished is given up. */
  public static final class Document implements AutoCloseable {
    /** What can be printed of a page, in dots, where it starts on the paper, and how many dots an inch has. */
    public final int width, height, left, top, dotsX, dotsY;
    /** How many times to send the pages. */
    public final int copies;
    private long handle;

    Document(long handle, int[] n) {
      this.handle = handle;
      width = n[0];
      height = n[1];
      left = n[2];
      top = n[3];
      dotsX = n[4];
      dotsY = n[5];
      copies = n[6];
    }

    private static void check(boolean done, String what) throws java.io.IOException {
      if (!done) throw new java.io.IOException(what);
    }

    public void startPage() throws java.io.IOException {
      check(nativeStartPage(handle), "startPage");
    }

    /** `rows` lines of `width` opaque pixels, from the line `y` on. */
    public void band(int y, int rows, int[] pixels) throws java.io.IOException {
      check(nativeBand(handle, y, rows, pixels), "band");
    }

    public void endPage() throws java.io.IOException {
      check(nativeEndPage(handle), "endPage");
    }

    public void finish() throws java.io.IOException {
      check(nativeFinish(handle), "finish");
    }

    @Override
    public void close() {
      if (handle != 0) nativeClose(handle);
      handle = 0;
    }
  }

  private HostPrinters() {}

  /** Those of now, without a word to any of them. */
  public static Printer[] list() {
    String[] flat = nativeList();
    Printer[] out = new Printer[flat.length / 2];
    for (int i = 0; i < out.length; i++) out[i] = new Printer(flat[2 * i], flat[2 * i + 1].equals("1"));
    return out;
  }

  /** Asks the driver, which may take its time; null when it is gone or does not answer. */
  public static Details describe(String printer) {
    String[][] text = new String[1][];
    int[] numbers = nativeDescribe(printer, text);
    return numbers == null ? null : new Details(numbers, text[0]);
  }

  public static Document open(Ticket t) throws java.io.IOException {
    Object[] out = new Object[2];
    int[] how = {t.paper, t.landscape ? 1 : 0, t.dotsX, t.dotsY, t.color ? 1 : 0, t.duplex, t.copies};
    long handle = nativeOpen(t.printer, t.title, t.file, how, out);
    if (handle == 0) throw new java.io.IOException((String) out[1]);
    return new Document(handle, (int[]) out[0]);
  }

  private static native String[] nativeList();

  private static native int[] nativeDescribe(String printer, String[][] text);

  private static native long nativeOpen(String printer, String title, String file, int[] how, Object[] out);

  private static native boolean nativeStartPage(long document);

  private static native boolean nativeBand(long document, int y, int rows, int[] pixels);

  private static native boolean nativeEndPage(long document);

  private static native boolean nativeFinish(long document);

  private static native void nativeClose(long document);
}
