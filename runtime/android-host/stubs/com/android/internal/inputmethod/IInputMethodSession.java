package com.android.internal.inputmethod;

import android.graphics.Rect;
import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.IInterface;
import android.view.inputmethod.CompletionInfo;
import android.view.inputmethod.CursorAnchorInfo;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.ExtractedText;

public interface IInputMethodSession extends IInterface {
  abstract class Stub extends Binder implements IInputMethodSession {
    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }

  void updateExtractedText(int token, ExtractedText text);
  void updateSelection(int oldSelStart, int oldSelEnd, int newSelStart, int newSelEnd, int candidatesStart,
      int candidatesEnd);
  void viewClicked(boolean focusChanged);
  void updateCursor(Rect newCursor);
  void displayCompletions(CompletionInfo[] completions);
  void appPrivateCommand(String action, Bundle data);
  void finishSession();
  void updateCursorAnchorInfo(CursorAnchorInfo cursorAnchorInfo);
  void removeImeSurface();
  void finishInput();
  void invalidateInput(EditorInfo editorInfo, IRemoteInputConnection inputConnection, int sessionId);
}
