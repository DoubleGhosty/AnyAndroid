package aa.host.services;

import aa.host.Reflect;
import android.content.pm.PackageInfo;
import android.webkit.IWebViewUpdateService;
import android.webkit.WebViewProviderInfo;
import android.webkit.WebViewProviderResponse;
import java.util.ArrayList;
import java.util.List;

/**
 * The "webviewupdate" service: WebViewUpdateService and WebViewUpdateServiceImpl2 of
 * android-17.0.0_r1, with SystemImpl's reading of the providers. WebViewUpdateManager.getInstance
 * (WebView.getCurrentWebViewPackage, WebViewFactory) throws "WebView not supported by device"
 * without it: GmsCore's processes ask for the current WebView package.
 *
 * <p>The providers are framework-res's config_webview_packages (SystemImpl). At boot
 * (prepareWebViewInSystemServer) the preferred one is chosen: the first available-by-default
 * provider (findPreferredWebViewPackage; no user choice, which only changeProviderAndSetting
 * makes). A provider is valid (validityResult) when installed with the
 * WebView library in its metadata (WebViewFactory.getWebViewLibrary); the image's providers are
 * system applications, hence valid whatever their signature (providerHasValidSignature), and their
 * factory version is the minimum version code.
 *
 * <p>The WebView an application shows is WebView2's (ADR-010, aa.host.webkit), not the provider's
 * code: no RELRO file is prepared (WebViewFactory.onWebViewProviderChanged starts no creation),
 * so the provider is ready as soon as chosen. Not done: the target SDK check
 * (UserPackage.hasCorrectTargetSdkVersion), changing the provider (changeProviderAndSetting
 * answers the current one), package changes after boot.
 */
public final class WebViewUpdateService extends IWebViewUpdateService.Stub {
  /** PackageManager.GET_META_DATA | GET_SIGNATURES | GET_SHARED_LIBRARY_FILES | MATCH_ANY_USER (SystemImpl). */
  private static final long PACKAGE_FLAGS = 0x80 | 0x40 | 0x400 | 0x400000;
  /** WebViewFactory.LIBLOAD_SUCCESS, LIBLOAD_FAILED_LISTING_WEBVIEW_PACKAGES. */
  private static final int LIBLOAD_SUCCESS = 0;
  private static final int LIBLOAD_FAILED_LISTING_WEBVIEW_PACKAGES = 4;

  private final PackageService packages;
  private final WebViewProviderInfo[] providers;
  private final WebViewProviderInfo defaultProvider;
  private PackageInfo current;

  public WebViewUpdateService(PackageService packages) {
    this.packages = packages;
    this.providers = readProviders();
    WebViewProviderInfo first = null;
    for (WebViewProviderInfo p : providers) {
      if (p.availableByDefault) {
        first = p;
        break;
      }
    }
    if (first == null) throw new IllegalStateException("No available by default WebView Provider.");
    this.defaultProvider = first;
    prepareWebViewInSystemServer();
  }

  /** SystemImpl's constructor: the <webviewprovider> elements of config_webview_packages. */
  private static WebViewProviderInfo[] readProviders() {
    List<WebViewProviderInfo> out = new ArrayList<>();
    Object res = Reflect.callStatic(Reflect.type("android.content.res.Resources"), "getSystem");
    int id = (Integer) Reflect.getStatic(Reflect.type("com.android.internal.R$xml"), "config_webview_packages");
    org.xmlpull.v1.XmlPullParser parser = (org.xmlpull.v1.XmlPullParser) Reflect.call(res, "getXml", id);
    try {
      // <webviewproviders>, then a <webviewprovider> per provider (their <signature> elements
      // do not matter for the image's providers, system applications).
      for (int e = parser.next(); e != 1 /* END_DOCUMENT */; e = parser.next()) {
        if (e != 2 /* START_TAG */ || !"webviewprovider".equals(parser.getName())) continue;
        String name = parser.getAttributeValue(null, "packageName");
        String description = parser.getAttributeValue(null, "description");
        if (name == null) throw new IllegalStateException("WebView provider in framework resources missing package name");
        if (description == null) throw new IllegalStateException("WebView provider in framework resources missing description");
        out.add(new WebViewProviderInfo(name, description, "true".equals(parser.getAttributeValue(null, "availableByDefault")),
            "true".equals(parser.getAttributeValue(null, "isFallback")), new String[0]));
      }
    } catch (java.io.IOException | org.xmlpull.v1.XmlPullParserException e) {
      throw new IllegalStateException("Error when parsing WebView config " + e);
    }
    return out.toArray(new WebViewProviderInfo[0]);
  }

  /** SystemImpl.getPackageInfoForProvider, then validityResult: the package, or null. */
  private PackageInfo validPackage(WebViewProviderInfo provider) {
    PackageInfo info = packages.getPackageInfo(provider.packageName, PACKAGE_FLAGS, 0);
    if (info == null || info.applicationInfo == null) return null;
    Object library = Reflect.callStatic(Reflect.type("android.webkit.WebViewFactory"), "getWebViewLibrary",
        info.applicationInfo);
    return library != null ? info : null;
  }

  /** prepareWebViewInSystemServer and findPreferredWebViewPackage. */
  private void prepareWebViewInSystemServer() {
    PackageInfo info = validPackage(defaultProvider);
    if (info == null) {
      System.err.println("E/WebViewUpdateServiceImpl2: Could not find valid WebView package to create relro with");
    }
    synchronized (this) {
      current = info;
    }
  }

  public void notifyRelroCreationCompleted() {}

  /** waitForAndGetProvider: ready at once (no RELRO creation), or no WebView package at all. */
  public WebViewProviderResponse waitForAndGetProvider() {
    PackageInfo info = getCurrentWebViewPackage();
    return new WebViewProviderResponse(info, info != null ? LIBLOAD_SUCCESS : LIBLOAD_FAILED_LISTING_WEBVIEW_PACKAGES);
  }

  /** changeProviderAndSetting: the provider stays the current one (not done here). */
  public String changeProviderAndSetting(String newProvider) {
    PackageInfo info = getCurrentWebViewPackage();
    return info != null ? info.packageName : "";
  }

  /** getValidWebViewPackages: the configured providers that are valid. */
  public WebViewProviderInfo[] getValidWebViewPackages() {
    List<WebViewProviderInfo> out = new ArrayList<>();
    for (WebViewProviderInfo p : providers) {
      if (validPackage(p) != null) out.add(p);
    }
    return out.toArray(new WebViewProviderInfo[0]);
  }

  public WebViewProviderInfo[] getAllWebViewPackages() {
    return providers.clone();
  }

  public synchronized String getCurrentWebViewPackageName() {
    return current != null ? current.packageName : null;
  }

  public synchronized PackageInfo getCurrentWebViewPackage() {
    return current;
  }

  public WebViewProviderInfo getDefaultWebViewPackage() {
    return defaultProvider;
  }
}
