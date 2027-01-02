package android.view.inputmethod;

import android.graphics.Matrix;
import android.graphics.RectF;

public final class CursorAnchorInfo {
  private CursorAnchorInfo() {}

  public Matrix getMatrix() {
    throw new RuntimeException("stub");
  }

  public float getInsertionMarkerHorizontal() {
    throw new RuntimeException("stub");
  }

  public float getInsertionMarkerTop() {
    throw new RuntimeException("stub");
  }

  public float getInsertionMarkerBottom() {
    throw new RuntimeException("stub");
  }

  public int getComposingTextStart() {
    throw new RuntimeException("stub");
  }

  public CharSequence getComposingText() {
    throw new RuntimeException("stub");
  }

  public RectF getCharacterBounds(int index) {
    throw new RuntimeException("stub");
  }
}
