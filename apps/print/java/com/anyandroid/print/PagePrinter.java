package com.anyandroid.print;

import aa.host.HostPrinters;
import android.graphics.Bitmap;
import android.graphics.Matrix;
import android.graphics.pdf.PdfRenderer;
import android.os.ParcelFileDescriptor;
import android.print.PageRange;
import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.atomic.AtomicBoolean;

/** The pages of a PDF, drawn for the printer at its own dots, each where it is on the paper, by bands. */
final class PagePrinter {
  interface Progress {
    /** From 0 to 1. */
    void done(float part);
  }

  /** A whole page at 600 dots an inch takes 140 MB. */
  private static final int BAND = 256;
  /** A point of a PDF. */
  private static final float POINTS = 72;
  private static final int WHITE = 0xFFFFFFFF;
  /** ParcelFileDescriptor.MODE_READ_ONLY, PdfRenderer.Page.RENDER_MODE_FOR_PRINT. */
  private static final int READ_ONLY = 0x10000000, FOR_PRINT = 2;

  private PagePrinter() {}

  /** False when it was stopped: the printer gives the document up. */
  static boolean print(File file, PageRange[] ranges, HostPrinters.Ticket ticket, AtomicBoolean stopped, Progress progress)
      throws IOException {
    try (PdfRenderer pdf = new PdfRenderer(ParcelFileDescriptor.open(file, READ_ONLY));
        HostPrinters.Document document = HostPrinters.open(ticket)) {
      List<Integer> pages = pages(ranges, pdf.getPageCount());
      Bitmap band = Bitmap.createBitmap(document.width, Math.min(BAND, document.height), Bitmap.Config.ARGB_8888);
      int[] pixels = new int[band.getWidth() * band.getHeight()];
      int done = 0;
      for (int copy = 0; copy < document.copies; copy++) {
        for (int page : pages) {
          document.startPage();
          try (PdfRenderer.Page p = pdf.openPage(page)) {
            for (int y = 0; y < document.height; y += band.getHeight()) {
              if (stopped.get()) return false;  // closed unfinished
              int rows = Math.min(band.getHeight(), document.height - y);
              Matrix where = new Matrix();
              where.setScale(document.dotsX / POINTS, document.dotsY / POINTS);
              where.postTranslate(-document.left, -document.top - y);
              band.eraseColor(WHITE);
              p.render(band, null, where, FOR_PRINT);
              band.getPixels(pixels, 0, band.getWidth(), 0, 0, band.getWidth(), rows);
              document.band(y, rows, pixels);
            }
          }
          document.endPage();
          progress.done((float) ++done / (pages.size() * document.copies));
        }
      }
      document.finish();
      return true;
    }
  }

  /** Those asked for: all when nothing is said. */
  private static List<Integer> pages(PageRange[] ranges, int count) {
    List<Integer> out = new ArrayList<>();
    if (ranges == null) ranges = new PageRange[] {new PageRange(0, count - 1)};
    for (PageRange r : ranges) {
      for (int i = r.getStart(); i <= Math.min(r.getEnd(), count - 1); i++) out.add(i);
    }
    return out;
  }
}
