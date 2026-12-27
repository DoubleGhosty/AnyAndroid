package android.graphics;

// Declaration of the framework class for javac only (see ../../../README.md).
public class PathIterator implements java.util.Iterator<PathIterator.Segment> {
  PathIterator() {}

  @Override
  public boolean hasNext() {
    throw new RuntimeException("stub");
  }

  @Override
  public Segment next() {
    throw new RuntimeException("stub");
  }

  public int peek() {
    throw new RuntimeException("stub");
  }

  public static class Segment {
    Segment() {}

    public final int getVerb() {
    throw new RuntimeException("stub");
    }

    public final float[] getPoints() {
    throw new RuntimeException("stub");
    }

    public final float getConicWeight() {
    throw new RuntimeException("stub");
    }
  }
}
