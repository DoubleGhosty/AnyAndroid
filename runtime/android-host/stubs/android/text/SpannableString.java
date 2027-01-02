package android.text;

// Declaration of the framework class for javac only (see ../../../README.md).
public class SpannableString implements CharSequence {
  public SpannableString(CharSequence source) {}

  public void setSpan(Object what, int start, int end, int flags) {}

  @Override
  public final int length() {
    throw new RuntimeException("stub");
  }

  @Override
  public final char charAt(int i) {
    throw new RuntimeException("stub");
  }

  @Override
  public final CharSequence subSequence(int start, int end) {
    throw new RuntimeException("stub");
  }
}
