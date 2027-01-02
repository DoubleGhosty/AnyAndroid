package aa.host;

import android.graphics.Bitmap;
import android.graphics.pdf.PdfRenderer;
import android.os.ParcelFileDescriptor;
import java.io.File;
import java.util.Arrays;

/**
 * The real printers of the PC, by hand (tools/dev/try-printers.sh), never in a test: their names and, for the one that makes a PDF
 * of what it is given, what it can do and two pages into a file, read again by a second run. The others are asked nothing.
 */
public final class PrintersProbe {
  private static final String TO_PDF = "Microsoft Print to PDF", FILE = "imprimante.pdf";
  private static final int[] COLORS = {0xFF0000FF, 0xFF009900};
  /** ParcelFileDescriptor.MODE_READ_ONLY, PdfRenderer.Page.RENDER_MODE_FOR_DISPLAY. */
  private static final int READ_ONLY = 0x10000000, FOR_DISPLAY = 1;

  private PrintersProbe() {}

  private static void say(String text) {
    System.out.println("imprimantes : " + text);
  }

  public static Object run(Object app) {
    new Thread(() -> {
      try {
        File made = new File("/sdcard/" + FILE);
        if (made.isFile()) read(made);
        else for (HostPrinters.Printer p : HostPrinters.list()) check(p);
      } catch (Throwable t) {
        say("échec " + t);
        t.printStackTrace();
      }
      ProcessLauncher.endFromProbe();
    }, "sonde").start();
    return Boolean.FALSE;
  }

  private static void check(HostPrinters.Printer printer) throws Exception {
    say("« " + printer.name + " »" + (printer.isDefault ? ", celle par défaut" : ""));
    if (!printer.name.equals(TO_PDF)) return;
    long start = System.nanoTime();
    HostPrinters.Details d = HostPrinters.describe(printer.name);
    long ms = (System.nanoTime() - start) / 1_000_000;
    if (d == null) {
      say("  muette, " + ms + " ms");
      return;
    }
    HostPrinters.Paper usual = d.papers[d.usualPaper];
    say("  « " + d.description + " », état " + d.state + ", " + d.papers.length + " papiers dont " + usual.name + " " + usual.width + " x "
        + usual.height + ", résolutions " + Arrays.toString(d.resolutions) + " (la " + (d.usualResolution + 1) + "e), couleur " + d.color + "/"
        + d.usuallyColor + ", recto verso " + d.duplex + "/" + d.usualDuplex + ", " + d.maxCopies + " exemplaires, bords "
        + d.left + " " + d.top + " " + d.right + " " + d.bottom + ", " + ms + " ms");
    print(printer.name, d);
  }

  /** In the directory of the process, that of the host: the upper half of each page has its colour. */
  private static void print(String printer, HostPrinters.Details d) throws Exception {
    HostPrinters.Ticket ticket = new HostPrinters.Ticket();
    ticket.printer = printer;
    ticket.title = "Essai";
    ticket.file = FILE;
    ticket.paper = d.papers[d.usualPaper].id;
    ticket.color = true;
    ticket.dotsX = d.resolutions[2 * d.usualResolution];
    ticket.dotsY = d.resolutions[2 * d.usualResolution + 1];
    long start = System.nanoTime();
    try (HostPrinters.Document document = HostPrinters.open(ticket)) {
      say("  page de " + document.width + " x " + document.height + " à " + document.dotsX + " x " + document.dotsY + " dpi, à partir de "
          + document.left + ", " + document.top + ", envoyée " + document.copies + " fois");
      int rows = 256;
      int[] band = new int[document.width * rows];
      for (int color : COLORS) {
        document.startPage();
        for (int y = 0; y < document.height; y += rows) {
          for (int i = 0; i < band.length; i++) band[i] = y + i / document.width < document.height / 2 ? color : 0xFFFFFFFF;
          document.band(y, Math.min(rows, document.height - y), band);
        }
        document.endPage();
      }
      document.finish();
    }
    say("  " + COLORS.length + " pages en " + (System.nanoTime() - start) / 1_000_000 + " ms");
  }

  private static void read(File file) throws Exception {
    try (PdfRenderer pdf = new PdfRenderer(ParcelFileDescriptor.open(file, READ_ONLY))) {
      say("fichier relu, " + file.length() + " octets, " + pdf.getPageCount() + " pages");
      for (int i = 0; i < pdf.getPageCount(); i++) {
        try (PdfRenderer.Page page = pdf.openPage(i)) {
          int w = page.getWidth(), h = page.getHeight();
          Bitmap picture = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
          picture.eraseColor(0xFFFFFFFF);
          page.render(picture, null, null, FOR_DISPLAY);
          int first = 0;
          while (first < h && picture.getPixel(w / 2, first) == 0xFFFFFFFF) first++;
          int last = first;
          while (last < h && picture.getPixel(w / 2, last) != 0xFFFFFFFF) last++;
          say("  page " + (i + 1) + ", " + w + " x " + h + " : " + String.format("#%08X", picture.getPixel(w / 2, h / 4)) + " de " + first + " à " + last
              + ", " + String.format("#%08X", picture.getPixel(w / 2, h * 3 / 4)) + " en bas");
        }
      }
    }
  }
}
