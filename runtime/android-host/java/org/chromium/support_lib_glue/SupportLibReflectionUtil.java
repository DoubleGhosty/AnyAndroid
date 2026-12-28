package org.chromium.support_lib_glue;

import java.lang.reflect.InvocationHandler;

/**
 * What androidx.webkit looks for, by this name, in the class loader of the WebView's provider: Chromium has it, and so
 * the host (aa.host.webkit.SupportLibrary).
 */
public final class SupportLibReflectionUtil {
  private SupportLibReflectionUtil() {}

  public static InvocationHandler createWebViewProviderFactory() {
    return aa.host.webkit.SupportLibrary.factory();
  }
}
