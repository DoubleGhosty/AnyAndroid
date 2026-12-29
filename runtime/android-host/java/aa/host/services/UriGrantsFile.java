package aa.host.services;

import android.net.Uri;
import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * The persisted URI permissions, /data/system/urigrants.xml, with the elements and attributes of
 * UriGrantsManagerService (android-17.0.0_r1), as text and not in Android's binary XML.
 */
final class UriGrantsFile {
  private static final File FILE = new File("/data/system/urigrants.xml");
  private static final Pattern GRANT = Pattern.compile("<uri-grant ([^>]*)/>");
  private static final Pattern ATTRIBUTE = Pattern.compile("(\\w+)=\"([^\"]*)\"");

  static final class Entry {
    final int sourceUserId, modeFlags;
    final String sourcePkg, targetPkg;
    final Uri uri;
    final boolean prefix;
    final long createdTime;

    Entry(int sourceUserId, String sourcePkg, String targetPkg, Uri uri, boolean prefix, int modeFlags, long createdTime) {
      this.sourceUserId = sourceUserId;
      this.sourcePkg = sourcePkg;
      this.targetPkg = targetPkg;
      this.uri = uri;
      this.prefix = prefix;
      this.modeFlags = modeFlags;
      this.createdTime = createdTime;
    }
  }

  List<Entry> read() {
    List<Entry> out = new ArrayList<>();
    if (!FILE.isFile()) return out;
    try {
      Matcher grant = GRANT.matcher(new String(Files.readAllBytes(FILE.toPath()), StandardCharsets.UTF_8));
      while (grant.find()) {
        java.util.Map<String, String> values = new java.util.HashMap<>();
        Matcher m = ATTRIBUTE.matcher(grant.group(1));
        while (m.find()) values.put(m.group(1), unescape(m.group(2)));
        out.add(new Entry(Integer.parseInt(values.get("sourceUserId")), values.get("sourcePkg"), values.get("targetPkg"),
            Uri.parse(values.get("uri")), Boolean.parseBoolean(values.get("prefix")), Integer.parseInt(values.get("modeFlags")),
            Long.parseLong(values.get("createdTime"))));
      }
    } catch (IOException | RuntimeException e) {
      System.err.println("WTF/UriGrantsManagerService: Failed reading Uri grants : " + e);
    }
    return out;
  }

  /** Written beside, then renamed over the old one (AtomicFile). */
  void write(List<Entry> entries) {
    StringBuilder out = new StringBuilder("<?xml version='1.0' encoding='UTF-8' standalone='yes' ?>\n<uri-grants>\n");
    for (Entry e : entries) {
      out.append("  <uri-grant sourceUserId=\"").append(e.sourceUserId).append("\" targetUserId=\"0\" sourcePkg=\"")
          .append(escape(e.sourcePkg)).append("\" targetPkg=\"").append(escape(e.targetPkg)).append("\" uri=\"")
          .append(escape(e.uri.toString())).append("\" prefix=\"").append(e.prefix).append("\" modeFlags=\"")
          .append(e.modeFlags).append("\" createdTime=\"").append(e.createdTime).append("\" />\n");
    }
    out.append("</uri-grants>\n");
    File temp = new File(FILE.getPath() + ".new");
    try {
      Files.createDirectories(FILE.getParentFile().toPath());
      Files.write(temp.toPath(), out.toString().getBytes(StandardCharsets.UTF_8));
    } catch (IOException e) {
      System.err.println("W/UriGrantsManagerService: Failed writing Uri grants : " + e);
      return;
    }
    if (!temp.renameTo(FILE)) System.err.println("W/UriGrantsManagerService: [AnyAndroid] fichier non remplacé : " + FILE);
  }

  private static String escape(String s) {
    return s.replace("&", "&amp;").replace("\"", "&quot;").replace("<", "&lt;").replace(">", "&gt;").replace("\n", "&#10;");
  }

  private static String unescape(String s) {
    return s.replace("&#10;", "\n").replace("&quot;", "\"").replace("&lt;", "<").replace("&gt;", ">").replace("&amp;", "&");
  }
}
