package aa.host.webkit;

import java.util.Locale;

/**
 * A rule of androidx.webkit on the origins of pages, as Chromium's OriginMatcher reads it: "*" (all), "scheme://" for a
 * scheme without hosts, "https://example.com", "https://example.com:8443", "https://*.example.com" (its subdomains, not
 * itself). Without a port, it is the scheme's own.
 */
final class OriginRule {
  final boolean any;
  final String scheme, host;  // host: "" when the scheme has none
  final int port;             // -1: all

  private OriginRule(boolean any, String scheme, String host, int port) {
    this.any = any;
    this.scheme = scheme;
    this.host = host;
    this.port = port;
  }

  static int defaultPort(String scheme) {
    return scheme.equals("https") ? 443 : scheme.equals("http") ? 80 : -1;
  }

  /** Null when the rule is not one. */
  static OriginRule parse(String raw) {
    raw = raw.trim();
    if (raw.equals("*")) return new OriginRule(true, "", "", -1);
    int at = raw.indexOf("://");
    if (at <= 0) return null;
    String scheme = raw.substring(0, at).toLowerCase(Locale.ROOT);
    String host = raw.substring(at + 3).toLowerCase(Locale.ROOT);
    if (scheme.indexOf('*') >= 0) return null;
    boolean web = defaultPort(scheme) > 0;
    if (host.isEmpty()) return web ? null : new OriginRule(false, scheme, "", -1);
    if (!web) return null;
    int port = defaultPort(scheme);
    int colon = host.lastIndexOf(':');
    if (colon > host.lastIndexOf(']')) {
      String digits = host.substring(colon + 1);
      if (!digits.matches("[0-9]{1,5}") || Integer.parseInt(digits) > 65535) return null;
      port = Integer.parseInt(digits);
      host = host.substring(0, colon);
    }
    boolean address = host.startsWith("[") && host.endsWith("]");
    if (host.isEmpty() || host.indexOf('/') >= 0 || host.indexOf('@') >= 0 || (!address && host.indexOf(':') >= 0)) return null;
    int star = host.lastIndexOf('*');
    if (star > 0 || (star == 0 && (!host.startsWith("*.") || host.length() == 2))) return null;
    return new OriginRule(false, scheme, host, port);
  }

  boolean matches(Origin origin) {
    if (any) return true;
    if (!scheme.equals(origin.scheme)) return false;
    if (host.isEmpty()) return true;
    if (port != origin.port) return false;
    return host.startsWith("*") ? origin.host.endsWith(host.substring(1)) : host.equals(origin.host);
  }

  /** [scheme, host, port], or null for all: what START of SupportLibrary reads. */
  String toJson() {
    if (any) return "null";
    return "[" + org.json.JSONObject.quote(scheme) + "," + org.json.JSONObject.quote(host) + "," + port + "]";
  }

  /** The origin of a document, from its URL. */
  static final class Origin {
    String scheme = "", host = "";
    int port = -1;

    static Origin of(String url) {
      Origin origin = new Origin();
      android.net.Uri uri = android.net.Uri.parse(url == null ? "" : url);
      String scheme = uri.getScheme();
      if (scheme == null) return origin;
      origin.scheme = scheme.toLowerCase(Locale.ROOT);
      if (defaultPort(origin.scheme) < 0) return origin;
      String host = uri.getHost();
      origin.host = host == null ? "" : host.toLowerCase(Locale.ROOT);
      origin.port = uri.getPort() < 0 ? defaultPort(origin.scheme) : uri.getPort();
      return origin;
    }

    /** As a browser writes it: "https://example.com", "null" when nothing can be the same. */
    @Override
    public String toString() {
      if (scheme.equals("file")) return "file://";
      if (host.isEmpty()) return "null";
      return scheme + "://" + host + (port == defaultPort(scheme) ? "" : ":" + port);
    }
  }
}
