package aa.host;

import android.app.Application;
import android.graphics.Bitmap;
import android.graphics.pdf.PdfRenderer;
import android.net.Uri;
import android.os.ParcelFileDescriptor;

/**
 * What "Save as PDF" left in the Downloads (e2e process-print-pdf-read, on the data of process-print-pdf), read from DocumentsUI,
 * which may: the document of ExternalStorageProvider, its pages and their colours.
 */
public final class SavedPdfProbe {
  private SavedPdfProbe() {}

  private static final String SAVED = "content://com.android.externalstorage.documents/document/primary%3ADownload%2Fessai.pdf";

  public static Object run(Object app) {
    new Thread(() -> {
      try (PdfRenderer pdf = new PdfRenderer((ParcelFileDescriptor) Reflect.call(((Application) app).getContentResolver(),
          "openFileDescriptor", Uri.parse(SAVED), "r"))) {
        System.out.println("enregistré : " + pdf.getPageCount() + " pages");
        for (int i = 0; i < pdf.getPageCount(); i++) {
          try (PdfRenderer.Page page = pdf.openPage(i)) {
            Bitmap seen = Bitmap.createBitmap(page.getWidth(), page.getHeight(), Bitmap.Config.ARGB_8888);
            page.render(seen, null, null, 1 /* RENDER_MODE_FOR_DISPLAY */);
            System.out.println("enregistré : page " + (i + 1) + ", " + page.getWidth() + " x " + page.getHeight() + ", "
                + String.format("#%08X", seen.getPixel(page.getWidth() / 2, page.getHeight() / 2)));
          }
        }
      } catch (Throwable t) {
        System.out.println("enregistré : échec " + t);
        t.printStackTrace();
      }
      ProcessLauncher.endFromProbe();
    }, "sonde").start();
    return Boolean.FALSE;
  }
}
