package com.android.internal.inputmethod;

import android.util.SparseArray;
import android.view.InputChannel;

public final class InputBindResult {
  public static final InputBindResult NULL = null;
  public static final InputBindResult NULL_EDITOR_INFO = null;
  public static final InputBindResult NOT_IME_TARGET_WINDOW = null;

  public InputBindResult(int result, IInputMethodSession method, SparseArray accessibilitySessions, InputChannel channel,
      String id, int sequence, boolean isInputMethodSuppressingSpellChecker) {}
}
