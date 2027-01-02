package android.view.inputmethod;

public class BaseInputConnection implements InputConnection {
  public BaseInputConnection(android.view.View targetView, boolean fullEditor) {}

  @Override
  public boolean commitText(CharSequence text, int newCursorPosition) {
    throw new RuntimeException("stub");
  }

  @Override
  public boolean setComposingText(CharSequence text, int newCursorPosition) {
    throw new RuntimeException("stub");
  }

  @Override
  public boolean finishComposingText() {
    throw new RuntimeException("stub");
  }

  @Override
  public void closeConnection() {}
}
