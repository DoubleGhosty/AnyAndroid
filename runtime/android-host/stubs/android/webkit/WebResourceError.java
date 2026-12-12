package android.webkit;

// Declaration of the framework class for javac only (see ../../../README.md).
public abstract class WebResourceError {
  public WebResourceError() {}
  public abstract int getErrorCode();
  public abstract CharSequence getDescription();
}
