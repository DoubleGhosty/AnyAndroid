package android.webkit;

public final class WebViewProviderInfo {
  public final String packageName;
  public final boolean availableByDefault;
  public final boolean isFallback;

  public WebViewProviderInfo(String packageName, String description, boolean availableByDefault, boolean isFallback,
      String[] signatures) {
    this.packageName = packageName;
    this.availableByDefault = availableByDefault;
    this.isFallback = isFallback;
  }
}
