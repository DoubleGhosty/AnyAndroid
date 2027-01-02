package android.view.inputmethod;

public interface InputConnection {
  boolean commitText(CharSequence text, int newCursorPosition);
  boolean setComposingText(CharSequence text, int newCursorPosition);
  boolean finishComposingText();
  void closeConnection();
}
