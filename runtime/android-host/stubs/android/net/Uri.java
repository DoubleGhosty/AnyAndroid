package android.net;

public abstract class Uri {
  public static Uri parse(String uriString) {
    throw new RuntimeException("stub");
  }

  public abstract String getScheme();
  public abstract String getHost();
  public abstract int getPort();

  public abstract String getAuthority();

  public abstract java.util.List<String> getPathSegments();

  public String getLastPathSegment() {
    throw new RuntimeException("stub");
  }
}
