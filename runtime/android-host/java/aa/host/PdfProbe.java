package aa.host;

import android.graphics.Bitmap;
import android.graphics.Matrix;
import android.graphics.Point;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.pdf.PdfEditor;
import android.graphics.pdf.PdfRenderer;
import android.graphics.pdf.content.PdfPageLinkContent;
import android.graphics.pdf.content.PdfPageTextContent;
import android.graphics.pdf.models.FormEditRecord;
import android.graphics.pdf.models.FormWidgetInfo;
import android.graphics.pdf.models.PageMatchBounds;
import android.os.ParcelFileDescriptor;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;

/**
 * android.graphics.pdf.PdfRenderer (e2e host-pdf): the PDF engine of the system image, run as it is, on a document written
 * here. Two pages of plain colours, a line of text, a link and a form with one field: sizes, pictures at their size, twice as
 * large and cut, the text, a search, the link, the field filled in, the document written again and read. Then what is no PDF;
 * and PdfEditor: sizes, boxes, a page made half as large and cut, another removed, the result read.
 */
public final class PdfProbe {
  private PdfProbe() {}

  private static final String TEXT = "Bonjour Android";

  private static String stream(String content) {
    return "<< /Length " + content.length() + " >>\nstream\n" + content + "\nendstream";
  }

  /** The objects of a document, from 1 on, then the table of where each starts. */
  private static byte[] document(String... objects) throws Exception {
    ByteArrayOutputStream out = new ByteArrayOutputStream();
    StringBuilder table = new StringBuilder("xref\n0 " + (objects.length + 1) + "\n0000000000 65535 f \n");
    out.write("%PDF-1.7\n".getBytes(StandardCharsets.US_ASCII));
    for (int i = 0; i < objects.length; i++) {
      table.append(String.format("%010d 00000 n \n", out.size()));
      out.write(((i + 1) + " 0 obj\n" + objects[i] + "\nendobj\n").getBytes(StandardCharsets.US_ASCII));
    }
    final int start = out.size();
    out.write((table + "trailer\n<< /Size " + (objects.length + 1) + " /Root 1 0 R >>\nstartxref\n" + start + "\n%%EOF\n")
        .getBytes(StandardCharsets.US_ASCII));
    return out.toByteArray();
  }

  /** One page of that size for each colour ("0 0 1"), which fills it but for a white border of 36 points. */
  static byte[] pages(int width, int height, String... colors) throws Exception {
    String[] objects = new String[2 + 2 * colors.length];
    StringBuilder kids = new StringBuilder();
    for (int i = 0; i < colors.length; i++) {
      kids.append(3 + 2 * i).append(" 0 R ");
      objects[2 + 2 * i] = "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 " + width + " " + height + "] /Contents " + (4 + 2 * i)
          + " 0 R /Resources << >> >>";
      objects[3 + 2 * i] = stream(colors[i] + " rg 36 36 " + (width - 72) + " " + (height - 72) + " re f");
    }
    objects[0] = "<< /Type /Catalog /Pages 2 0 R >>";
    objects[1] = "<< /Type /Pages /Kids [" + kids + "] /Count " + colors.length + " >>";
    return document(objects);
  }

  private static byte[] sample() throws Exception {
    return document(
        "<< /Type /Catalog /Pages 2 0 R /AcroForm << /Fields [9 0 R] /DR << /Font << /F1 7 0 R >> >> /DA (/F1 10 Tf 0 g) >> >>",
        "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Contents 5 0 R /Resources << /Font << /F1 7 0 R >> >>"
            + " /Annots [8 0 R 9 0 R] >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 200] /Contents 6 0 R /Resources << >> >>",
        stream("1 0 0 rg 0 0 100 50 re f 0 0 1 rg 100 50 100 50 re f 0 g BT /F1 12 Tf 4 80 Td (" + TEXT + ") Tj ET"),
        stream("0 1 0 rg 0 0 100 200 re f"),
        "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
        "<< /Type /Annot /Subtype /Link /Rect [10 10 60 30] /Border [0 0 0]"
            + " /A << /Type /Action /S /URI /URI (https://example.com/aide) >> >>",
        "<< /Type /Annot /Subtype /Widget /FT /Tx /T (nom) /V (Ada) /Rect [120 10 190 30] /DA (/F1 10 Tf 0 g) /P 3 0 R /F 4 >>");
  }

  private static ParcelFileDescriptor file(String name, byte[] content) throws Exception {
    File file = new File("/data/local/tmp/" + name);
    if (content != null) {
      try (FileOutputStream out = new FileOutputStream(file)) {
        out.write(content);
      }
    }
    return ParcelFileDescriptor.open(file, content != null ? 0x10000000 : 0x3C000000);  // to read; or new, to write
  }

  private static String rect(RectF r) {
    return Math.round(r.left) + "," + Math.round(r.top) + "-" + Math.round(r.right) + "," + Math.round(r.bottom);
  }

  private static String picture(PdfRenderer.Page page, int width, int height, Rect clip, Matrix matrix, int mode, int... at) {
    Bitmap bitmap = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
    page.render(bitmap, clip, matrix, mode);
    StringBuilder out = new StringBuilder();
    for (int i = 0; i < at.length; i += 2) out.append(' ').append(String.format("%08x", bitmap.getPixel(at[i], at[i + 1])));
    return out.toString();
  }

  /** How many pixels of the line of text have ink. */
  private static int ink(PdfRenderer.Page page) {
    Bitmap bitmap = Bitmap.createBitmap(200, 100, Bitmap.Config.ARGB_8888);
    page.render(bitmap, null, null, 1);
    int count = 0;
    for (int y = 5; y < 30; y++) {
      for (int x = 0; x < 98; x++) count += bitmap.getPixel(x, y) >>> 24 > 128 ? 1 : 0;
    }
    return count;
  }

  private static void fields(PdfRenderer.Page page) {
    for (FormWidgetInfo w : page.getFormWidgetInfos()) {
      Rect r = w.getWidgetRect();
      System.out.println("champ " + w.getWidgetIndex() + " : type " + w.getWidgetType() + ", " + w.getWidgetName() + " = \""
          + w.getTextValue() + "\", " + r.left + "," + r.top + "-" + r.right + "," + r.bottom);
    }
  }

  private static void read(String what, ParcelFileDescriptor file) {
    try (PdfRenderer renderer = new PdfRenderer(file)) {
      System.out.println(what + " : " + renderer.getPageCount() + " page(s)");
    } catch (Throwable t) {
      System.out.println(what + " : " + t);
    }
  }

  private static void edit() throws Exception {
    PdfEditor editor = new PdfEditor(file("aa-pdf.pdf", sample()));
    Point size = new Point();
    editor.getPageSize(1, size);
    Rect media = new Rect(), crop = new Rect();
    final boolean hasMedia = editor.getPageMediaBox(1, media), hasCrop = editor.getPageCropBox(1, crop);
    System.out.println("éditeur : " + editor.getPageCount() + " pages, " + size.x + "x" + size.y + ", feuille " + hasMedia + " "
        + media.left + "," + media.top + "-" + media.right + "," + media.bottom + ", cadre " + hasCrop + ", à l'échelle "
        + editor.shouldScaleForPrinting());
    editor.setPageCropBox(1, new Rect(0, 100, 100, 200));
    editor.setPageMediaBox(1, new Rect(0, 50, 100, 200));
    final boolean cropped = editor.getPageCropBox(1, crop) && editor.getPageMediaBox(1, media);
    editor.getPageSize(1, size);
    System.out.println("cadre : " + cropped + " " + crop.left + "," + crop.top + "-" + crop.right + "," + crop.bottom + ", feuille "
        + media.left + "," + media.top + "-" + media.right + "," + media.bottom + ", page " + size.x + "x" + size.y);
    Matrix half = new Matrix();
    half.setScale(0.5f, 0.5f);
    editor.setTransformAndClip(0, half, new Rect(0, 0, 60, 100));
    editor.removePage(1);
    System.out.println("reste : " + editor.getPageCount());
    editor.write(file("aa-pdf-4.pdf", null));
    editor.close();
    try (PdfRenderer renderer = new PdfRenderer(ParcelFileDescriptor.open(new File("/data/local/tmp/aa-pdf-4.pdf"), 0x10000000));
        PdfRenderer.Page page = renderer.openPage(0)) {
      System.out.println("réduite : " + renderer.getPageCount() + " page, " + page.getWidth() + "x" + page.getHeight() + ","
          + picture(page, 200, 100, null, null, 1, 5, 45, 5, 27, 45, 45, 5, 55, 55, 20, 55, 30, 65, 20));
    }
    try {
      new PdfEditor(file("aa-pdf-3.pdf", "bonjour".getBytes(StandardCharsets.US_ASCII)));
    } catch (Throwable t) {
      System.out.println("éditeur, pas un PDF : " + t);
    }
  }

  public static void main(String[] args) throws Exception {
    try (PdfRenderer renderer = new PdfRenderer(file("aa-pdf.pdf", sample()))) {
      System.out.println("pages : " + renderer.getPageCount() + ", formulaire " + renderer.getPdfFormType() + ", mise à l'échelle "
          + renderer.shouldScaleForPrinting());
      try (PdfRenderer.Page page = renderer.openPage(0)) {
        System.out.println("page " + page.getIndex() + " : " + page.getWidth() + "x" + page.getHeight() + ","
            + picture(page, 200, 100, null, null, 1, 5, 95, 95, 55, 105, 45, 195, 5, 5, 45, 105, 55));
        Matrix twice = new Matrix();
        twice.setScale(2, 2);
        System.out.println("deux fois, coupée :" + picture(page, 400, 200, new Rect(0, 0, 300, 150), twice, 2, 10, 140, 10, 160, 290, 10,
            310, 10));
        final int ink = ink(page);
        System.out.println("encre du texte : " + (ink > 150 && ink < 900 ? "oui" : "non, " + ink));
        for (PdfPageTextContent text : page.getTextContents()) System.out.println("texte : " + text.getText().trim());
        for (PageMatchBounds match : page.searchText("Android")) {
          RectF r = match.getBounds().get(0);
          System.out.println("trouvé à " + match.getTextStartIndex() + ", entre " + Math.round(r.left / 10) * 10 + " et "
              + Math.round(r.right / 10) * 10);
        }
        for (PdfPageLinkContent link : page.getLinkContents()) {
          System.out.println("lien : " + link.getUri() + ", " + rect(link.getBounds().get(0)));
        }
        fields(page);
        page.applyEdit(new FormEditRecord.Builder(2, 0, 0).setText("Grace").build());  // EDIT_TYPE_SET_TEXT
        fields(page);
      }
      try (PdfRenderer.Page page = renderer.openPage(1)) {
        System.out.println("page " + page.getIndex() + " : " + page.getWidth() + "x" + page.getHeight() + ","
            + picture(page, 50, 100, null, null, 1, 0, 0, 49, 99));
      }
      renderer.write(file("aa-pdf-2.pdf", null), false);
    }
    File written = new File("/data/local/tmp/aa-pdf-2.pdf");
    try (PdfRenderer renderer = new PdfRenderer(ParcelFileDescriptor.open(written, 0x10000000));
        PdfRenderer.Page page = renderer.openPage(0)) {
      System.out.println("relue : " + renderer.getPageCount() + " pages");
      fields(page);
    }
    read("pas un PDF", file("aa-pdf-3.pdf", "bonjour".getBytes(StandardCharsets.US_ASCII)));
    read("sans page", file("aa-pdf-3.pdf", document("<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Kids [] /Count 0 >>")));
    edit();
  }
}
