package aa.host;

import android.app.Activity;
import android.os.Bundle;
import android.os.CancellationSignal;
import android.os.ParcelFileDescriptor;
import android.print.PageRange;
import android.print.PrintAttributes;
import android.print.PrintDocumentAdapter;
import android.print.PrintDocumentInfo;
import android.print.PrintJob;
import android.print.PrintManager;
import java.io.File;
import java.io.FileOutputStream;
import java.nio.file.Files;
import java.util.Arrays;

/**
 * An application that prints (e2e process-print*), in basic-activity: a document of two pages, one blue and one green, made for
 * the paper the print dialog asks for, which starts as the application would have it: A4 lying, in grey, on both sides. What its
 * adapter is asked, then the states of its job, until it ends or is cancelled. By hand, /sdcard/a-imprimer.pdf, one upright A4
 * page, is printed instead.
 */
public final class PrintProbe {
  private PrintProbe() {}

  private static final long LONGEST_MS = 240_000;
  private static final File OWN = new File("/sdcard/a-imprimer.pdf");

  private static void say(String text) {
    System.out.println("impression : " + text);
  }

  static Activity activity() {
    Object thread = Reflect.callStatic(Reflect.type("android.app.ActivityThread"), "currentActivityThread");
    Object record = ((java.util.Map<?, ?>) Reflect.get(thread, "mActivities")).values().iterator().next();
    return (Activity) Reflect.get(record, "activity");
  }

  /** Both pages, whatever pages are asked for: an adapter may write more. */
  private static final class Pages extends PrintDocumentAdapter {
    private int width, height;

    @Override
    public void onStart() {
      say("début");
    }

    @Override
    public void onLayout(PrintAttributes before, PrintAttributes now, CancellationSignal signal, LayoutResultCallback callback,
        Bundle extras) {
      PrintAttributes.MediaSize paper = now.getMediaSize();
      int w = Math.round(paper.getWidthMils() * 72 / 1000f), h = Math.round(paper.getHeightMils() * 72 / 1000f);
      say("mise en page, " + paper.getId() + ", " + w + " x " + h + " points" + (extras.getBoolean("EXTRA_PRINT_PREVIEW", false) ? ", aperçu" : ""));
      boolean changed = w != width || h != height;
      width = w;
      height = h;
      callback.onLayoutFinished(new PrintDocumentInfo.Builder("essai.pdf").setPageCount(OWN.exists() ? 1 : 2).build(), changed);
    }

    @Override
    public void onWrite(PageRange[] pages, ParcelFileDescriptor fd, CancellationSignal signal, WriteResultCallback callback) {
      say("pages demandées " + Arrays.toString(pages));
      try (FileOutputStream out = new ParcelFileDescriptor.AutoCloseOutputStream(fd)) {
        out.write(OWN.exists() ? Files.readAllBytes(OWN.toPath()) : PdfProbe.pages(width, height, "0 0 1", "0 0.6 0"));
      } catch (Exception e) {
        callback.onWriteFailed(String.valueOf(e));
        return;
      }
      callback.onWriteFinished(new PageRange[] {new PageRange(0, OWN.exists() ? 0 : 1)});
    }

    @Override
    public void onFinish() {
      say("fin");
    }
  }

  private static String state(int state) {
    String[] names = {"?", "créé", "en attente", "commencé", "bloqué", "terminé", "échoué", "annulé"};
    return state > 0 && state < names.length ? names[state] : String.valueOf(state);
  }

  public static Object run(Object app) {
    Activity activity = activity();
    PrintAttributes.MediaSize a4 = PrintAttributes.MediaSize.ISO_A4;
    PrintAttributes wanted = OWN.exists() ? new PrintAttributes.Builder().setMediaSize(a4).build()
        : new PrintAttributes.Builder().setMediaSize(a4.asLandscape()).setColorMode(PrintAttributes.COLOR_MODE_MONOCHROME)
            .setDuplexMode(PrintAttributes.DUPLEX_MODE_LONG_EDGE).build();
    return print(activity, "Essai", new Pages(), wanted);
  }

  /** Opens the dialog for that document, and says what becomes of it. */
  static Object print(Activity activity, String name, PrintDocumentAdapter document, PrintAttributes wanted) {
    PrintJob job = ((PrintManager) Reflect.call(activity, "getSystemService", "print")).print(name, document, wanted);
    say(job == null ? "aucun travail" : "travail « " + job.getInfo().getLabel() + " », " + state(job.getInfo().getState()));
    new Thread(() -> {
      try {
        int last = 1;
        for (long end = System.currentTimeMillis() + LONGEST_MS; job != null && last < 5 && System.currentTimeMillis() < end; Thread.sleep(200)) {
          int now = job.getInfo().getState();
          if (now != last) say(state(now));
          last = now;
        }
      } catch (Throwable t) {
        say("échec " + t);
        t.printStackTrace();
      }
      ProcessLauncher.endFromProbe();
    }, "sonde").start();
    return Boolean.FALSE;
  }
}
