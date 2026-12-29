package aa.host.webkit;

import android.webkit.WebSettings;

/**
 * The settings of a WebView, with Android's defaults (JavaScript off). What WebView2 applies:
 * JavaScript and the user agent; the rest is kept and read back. Settings left out of this class
 * (enums: layout algorithm, plugin state, zoom density) answer null, logged once.
 */
final class HostWebSettings extends WebSettings {
  private final HostWebView view;
  private boolean javascript;
  private String userAgent;
  private boolean wideViewPort, overviewMode, domStorage, database, fileAccess, contentAccess = true;
  private boolean multipleWindows, openWindowsAutomatically, gestureForMedia = true, loadImages = true;
  private boolean blockImages, blockLoads, offscreenPreRaster, safeBrowsing = true, zoom = true;
  private boolean builtInZoom, displayZoom = true, saveFormData, geolocation = true, fileUrls, universalFileUrls;
  private int cacheMode = -1;  // LOAD_DEFAULT
  private int textZoom = 100;
  private int mixedContent = 1;  // MIXED_CONTENT_NEVER_ALLOW
  private int fontSize = 16, fixedFontSize = 13, minFontSize = 8, minLogicalFontSize = 8;
  private int forceDark = 1;  // FORCE_DARK_AUTO
  private int disabledMenuItems;
  private String encoding = "UTF-8";

  HostWebSettings(HostWebView view) {
    this.view = view;
  }

  private void push() {
    view.applySettings(javascript, getUserAgentString());
  }

  public synchronized void setJavaScriptEnabled(boolean flag) {
    javascript = flag;
    push();
  }

  public synchronized boolean getJavaScriptEnabled() {
    return javascript;
  }

  public synchronized void setUserAgentString(String ua) {
    userAgent = ua == null || ua.isEmpty() ? null : ua;
    push();
  }

  public synchronized String getUserAgentString() {
    return userAgent != null ? userAgent : WebViewHost.defaultUserAgent();
  }

  public synchronized void setUserAgent(int ua) {}

  public synchronized int getUserAgent() {
    return 0;
  }

  public synchronized void setUseWideViewPort(boolean use) {
    wideViewPort = use;
  }

  public synchronized boolean getUseWideViewPort() {
    return wideViewPort;
  }

  public synchronized void setLoadWithOverviewMode(boolean overview) {
    overviewMode = overview;
  }

  public synchronized boolean getLoadWithOverviewMode() {
    return overviewMode;
  }

  public synchronized void setDomStorageEnabled(boolean flag) {
    domStorage = flag;
  }

  public synchronized boolean getDomStorageEnabled() {
    return domStorage;
  }

  public synchronized void setDatabaseEnabled(boolean flag) {
    database = flag;
  }

  public synchronized boolean getDatabaseEnabled() {
    return database;
  }

  public synchronized void setAllowFileAccess(boolean allow) {
    fileAccess = allow;
  }

  public synchronized boolean getAllowFileAccess() {
    return fileAccess;
  }

  public synchronized void setAllowContentAccess(boolean allow) {
    contentAccess = allow;
  }

  public synchronized boolean getAllowContentAccess() {
    return contentAccess;
  }

  public synchronized void setAllowFileAccessFromFileURLs(boolean flag) {
    fileUrls = flag;
  }

  public synchronized boolean getAllowFileAccessFromFileURLs() {
    return fileUrls;
  }

  public synchronized void setAllowUniversalAccessFromFileURLs(boolean flag) {
    universalFileUrls = flag;
  }

  public synchronized boolean getAllowUniversalAccessFromFileURLs() {
    return universalFileUrls;
  }

  public synchronized void setSupportMultipleWindows(boolean support) {
    multipleWindows = support;
  }

  public synchronized boolean supportMultipleWindows() {
    return multipleWindows;
  }

  public synchronized void setJavaScriptCanOpenWindowsAutomatically(boolean flag) {
    openWindowsAutomatically = flag;
  }

  public synchronized boolean getJavaScriptCanOpenWindowsAutomatically() {
    return openWindowsAutomatically;
  }

  public synchronized void setMediaPlaybackRequiresUserGesture(boolean require) {
    gestureForMedia = require;
  }

  public synchronized boolean getMediaPlaybackRequiresUserGesture() {
    return gestureForMedia;
  }

  public synchronized void setLoadsImagesAutomatically(boolean flag) {
    loadImages = flag;
  }

  public synchronized boolean getLoadsImagesAutomatically() {
    return loadImages;
  }

  public synchronized void setBlockNetworkImage(boolean flag) {
    blockImages = flag;
  }

  public synchronized boolean getBlockNetworkImage() {
    return blockImages;
  }

  public synchronized void setBlockNetworkLoads(boolean flag) {
    blockLoads = flag;
  }

  public synchronized boolean getBlockNetworkLoads() {
    return blockLoads;
  }

  public synchronized void setOffscreenPreRaster(boolean enabled) {
    offscreenPreRaster = enabled;
  }

  public synchronized boolean getOffscreenPreRaster() {
    return offscreenPreRaster;
  }

  public synchronized void setSafeBrowsingEnabled(boolean enabled) {
    safeBrowsing = enabled;
  }

  public synchronized boolean getSafeBrowsingEnabled() {
    return safeBrowsing;
  }

  public synchronized void setSupportZoom(boolean support) {
    zoom = support;
  }

  public synchronized boolean supportZoom() {
    return zoom;
  }

  public synchronized void setBuiltInZoomControls(boolean enabled) {
    builtInZoom = enabled;
  }

  public synchronized boolean getBuiltInZoomControls() {
    return builtInZoom;
  }

  public synchronized void setDisplayZoomControls(boolean enabled) {
    displayZoom = enabled;
  }

  public synchronized boolean getDisplayZoomControls() {
    return displayZoom;
  }

  public synchronized void setSaveFormData(boolean save) {
    saveFormData = save;
  }

  public synchronized boolean getSaveFormData() {
    return saveFormData;
  }

  public synchronized void setSavePassword(boolean save) {}

  public synchronized boolean getSavePassword() {
    return false;
  }

  public synchronized void setGeolocationEnabled(boolean flag) {
    geolocation = flag;
  }

  synchronized boolean geolocationEnabled() {
    return geolocation;
  }

  public synchronized void setGeolocationDatabasePath(String databasePath) {}

  public synchronized void setDatabasePath(String databasePath) {}

  public synchronized String getDatabasePath() {
    return "";
  }

  public synchronized void setAppCacheEnabled(boolean flag) {}

  public synchronized void setNeedInitialFocus(boolean flag) {}

  public synchronized void setCacheMode(int mode) {
    cacheMode = mode;
  }

  public synchronized int getCacheMode() {
    return cacheMode;
  }

  public synchronized void setTextZoom(int textZoom) {
    this.textZoom = textZoom;
  }

  public synchronized int getTextZoom() {
    return textZoom;
  }

  public synchronized void setMixedContentMode(int mode) {
    mixedContent = mode;
  }

  public synchronized int getMixedContentMode() {
    return mixedContent;
  }

  public synchronized void setDefaultFontSize(int size) {
    fontSize = size;
  }

  public synchronized int getDefaultFontSize() {
    return fontSize;
  }

  public synchronized void setDefaultFixedFontSize(int size) {
    fixedFontSize = size;
  }

  public synchronized int getDefaultFixedFontSize() {
    return fixedFontSize;
  }

  public synchronized void setMinimumFontSize(int size) {
    minFontSize = size;
  }

  public synchronized int getMinimumFontSize() {
    return minFontSize;
  }

  public synchronized void setMinimumLogicalFontSize(int size) {
    minLogicalFontSize = size;
  }

  public synchronized int getMinimumLogicalFontSize() {
    return minLogicalFontSize;
  }

  public synchronized void setDefaultTextEncodingName(String encoding) {
    this.encoding = encoding;
  }

  public synchronized String getDefaultTextEncodingName() {
    return encoding;
  }

  public synchronized void setForceDark(int forceDark) {
    this.forceDark = forceDark;
  }

  public synchronized int getForceDark() {
    return forceDark;
  }

  public synchronized void setAlgorithmicDarkeningAllowed(boolean allow) {}

  public synchronized boolean isAlgorithmicDarkeningAllowed() {
    return false;
  }

  public synchronized void setDisabledActionModeMenuItems(int menuItems) {
    disabledMenuItems = menuItems;
  }

  public synchronized int getDisabledActionModeMenuItems() {
    return disabledMenuItems;
  }

  public synchronized void setStandardFontFamily(String font) {}

  public synchronized void setFixedFontFamily(String font) {}

  public synchronized void setSansSerifFontFamily(String font) {}

  public synchronized void setSerifFontFamily(String font) {}

  public synchronized void setCursiveFontFamily(String font) {}

  public synchronized void setFantasyFontFamily(String font) {}

  public synchronized void setLightTouchEnabled(boolean enabled) {}

  public synchronized void setEnableSmoothTransition(boolean enable) {}

  public synchronized void setPluginsEnabled(boolean flag) {}

  public synchronized void setVideoOverlayForEmbeddedEncryptedVideoEnabled(boolean flag) {}
}
