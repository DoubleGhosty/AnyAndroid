package aa.host.webkit;

import android.os.Bundle;
import android.os.CancellationSignal;
import android.os.ParcelFileDescriptor;
import android.print.PageRange;
import android.print.PrintAttributes;
import android.print.PrintDocumentAdapter;
import android.print.PrintDocumentInfo;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.file.Files;
import java.util.Base64;

/**
 * The page of a WebView as a document to print: AwPrintDocumentAdapter and AwPdfExporter of Chromium. Like them, it says how many
 * pages there are once they are written, and keeps its WebView, which an application may have made for this and forgotten.
 */
final class PrintedPage extends PrintDocumentAdapter {
  /** ParcelFileDescriptor.MODE_READ_ONLY. */
  private static final int READ_ONLY = 0x10000000;
  /** The end of PageRange.ALL_PAGES. */
  private static final int LAST = Integer.MAX_VALUE;

  private final HostWebView view;
  private final String name;
  private PrintAttributes paper;

  PrintedPage(HostWebView view, String name) {
    this.view = view;
    this.name = name;
  }

  @Override
  public void onLayout(PrintAttributes before, PrintAttributes now, CancellationSignal signal, LayoutResultCallback callback, Bundle extras) {
    paper = now;
    callback.onLayoutFinished(new PrintDocumentInfo.Builder(name).build(), true);
  }

  @Override
  public void onWrite(PageRange[] pages, ParcelFileDescriptor destination, CancellationSignal signal, WriteResultCallback callback) {
    if (pages == null || pages.length == 0) {
      callback.onWriteFailed(null);
      return;
    }
    if (paper.getMediaSize() == null) throw new IllegalArgumentException("attributes must specify a media size");
    if (paper.getMinMargins() == null) throw new IllegalArgumentException("attributes must specify margins");
    PrintAttributes.Margins margins = paper.getMinMargins();
    float[] inches = {paper.getMediaSize().getWidthMils(), paper.getMediaSize().getHeightMils(), margins.getLeftMils(), margins.getTopMils(),
        margins.getRightMils(), margins.getBottomMils()};
    for (int i = 0; i < inches.length; i++) inches[i] /= 1000;
    boolean all = pages.length == 1 && pages[0].getStart() == 0 && pages[0].getEnd() == LAST;
    view.print(inches, all ? "" : numbers(pages), document -> new Thread(() -> {
      try {
        int count = write(document, destination);
        callback.onWriteFinished(all ? new PageRange[] {new PageRange(0, count - 1)} : pages);
      } catch (IOException | RuntimeException e) {
        callback.onWriteFailed(null);
      }
    }, "printing").start());
  }

  /** From 1, and the browser stops at the last one there is. */
  private static String numbers(PageRange[] pages) {
    StringBuilder out = new StringBuilder();
    for (PageRange p : pages) {
      if (out.length() > 0) out.append(',');
      out.append(p.getStart() + 1).append('-').append(Math.min(p.getEnd(), LAST - 1) + 1);
    }
    return out.toString();
  }

  /** How many pages it has. */
  private int write(String document, ParcelFileDescriptor destination) throws IOException {
    File file = File.createTempFile("page", ".pdf", view.webView.getContext().getCacheDir());
    try (FileOutputStream out = new ParcelFileDescriptor.AutoCloseOutputStream(destination)) {
      if (document.isEmpty()) throw new IOException("no document");
      Files.write(file.toPath(), Base64.getDecoder().decode(document));
      Files.copy(file.toPath(), out);
      try (android.graphics.pdf.PdfRenderer pdf = new android.graphics.pdf.PdfRenderer(ParcelFileDescriptor.open(file, READ_ONLY))) {
        return pdf.getPageCount();
      }
    } finally {
      file.delete();
    }
  }
}
