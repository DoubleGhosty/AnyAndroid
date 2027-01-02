package com.anyandroid.print;

import aa.host.HostPrinters;
import android.print.PrintAttributes;
import android.print.PrintAttributes.MediaSize;
import android.print.PrintJobInfo;
import android.print.PrinterCapabilitiesInfo;
import android.print.PrinterId;

/** What a printer can do, as Android says it, and what Android asks for, as Windows says it. */
final class Papers {
  /** Between what a driver and Android write for the same paper: a millimetre. */
  private static final int SAME = 40;

  private Papers() {}

  /** The sizes of a printer, in the order of its papers: Android's own where there is one, which it names in the user's language. */
  private static MediaSize[] sizes(HostPrinters.Details details) {
    MediaSize[] out = new MediaSize[details.papers.length];
    for (int i = 0; i < out.length; i++) {
      HostPrinters.Paper paper = details.papers[i];
      MediaSize found = null;
      for (MediaSize known : MediaSize.getAllPredefinedSizes()) {
        boolean closer = known.isPortrait() && distance(known, paper) <= SAME && (found == null || distance(known, paper) < distance(found, paper));
        if (closer && !contains(out, known)) found = known;
      }
      out[i] = found != null ? found : new MediaSize("windows_" + paper.id, paper.name, paper.width, paper.height);
    }
    return out;
  }

  private static int distance(MediaSize size, HostPrinters.Paper paper) {
    return Math.max(Math.abs(size.getWidthMils() - paper.width), Math.abs(size.getHeightMils() - paper.height));
  }

  /** Two papers of one size (two trays, with and without borders) are two sizes for Android: the first has its name. */
  private static boolean contains(MediaSize[] sizes, MediaSize size) {
    for (MediaSize s : sizes) if (s != null && s.getId().equals(size.getId())) return true;
    return false;
  }

  static PrinterCapabilitiesInfo capabilities(PrinterId printer, HostPrinters.Details details) {
    PrinterCapabilitiesInfo.Builder out = new PrinterCapabilitiesInfo.Builder(printer);
    MediaSize[] sizes = sizes(details);
    for (int i = 0; i < sizes.length; i++) out.addMediaSize(sizes[i], i == details.usualPaper);
    for (int i = 0; i < details.resolutions.length; i += 2) {
      int x = details.resolutions[i], y = details.resolutions[i + 1];
      String label = x == y ? x + " dpi" : x + " x " + y + " dpi";
      out.addResolution(new PrintAttributes.Resolution(x + "x" + y, label, x, y), i / 2 == details.usualResolution);
    }
    int color = PrintAttributes.COLOR_MODE_COLOR, gray = PrintAttributes.COLOR_MODE_MONOCHROME;
    out.setColorModes(details.color ? color | gray : gray, details.usuallyColor ? color : gray);
    out.setDuplexModes(details.duplex, details.usualDuplex);
    out.setMinMargins(new PrintAttributes.Margins(details.left, details.top, details.right, details.bottom));
    return out.build();
  }

  /** Null when the printer is gone, or has not that paper any more. */
  static HostPrinters.Ticket ticket(PrintJobInfo job) {
    HostPrinters.Ticket out = new HostPrinters.Ticket();
    out.printer = job.getPrinterId().getLocalId();
    out.title = job.getLabel();
    HostPrinters.Details details = HostPrinters.describe(out.printer);
    if (details == null) return null;
    PrintAttributes wanted = job.getAttributes();
    MediaSize size = wanted.getMediaSize();
    MediaSize[] sizes = sizes(details);
    int paper = 0;
    while (paper < sizes.length && !sizes[paper].getId().equals(size.getId())) paper++;
    if (paper == sizes.length) return null;
    out.paper = details.papers[paper].id;
    out.landscape = !size.isPortrait();
    out.dotsX = wanted.getResolution().getHorizontalDpi();
    out.dotsY = wanted.getResolution().getVerticalDpi();
    out.color = wanted.getColorMode() == PrintAttributes.COLOR_MODE_COLOR;
    if (wanted.getDuplexMode() != 0) out.duplex = wanted.getDuplexMode();
    out.copies = job.getCopies();
    return out;
  }
}
