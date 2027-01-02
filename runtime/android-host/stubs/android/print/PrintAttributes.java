package android.print;

public final class PrintAttributes {
  public static final int COLOR_MODE_MONOCHROME = Stubs.integer();
  public static final int COLOR_MODE_COLOR = Stubs.integer();
  public static final int DUPLEX_MODE_LONG_EDGE = Stubs.integer();

  public MediaSize getMediaSize() {
    throw new RuntimeException("stub");
  }

  public Margins getMinMargins() {
    throw new RuntimeException("stub");
  }

  public Resolution getResolution() {
    throw new RuntimeException("stub");
  }

  public int getColorMode() {
    throw new RuntimeException("stub");
  }

  public int getDuplexMode() {
    throw new RuntimeException("stub");
  }

  public static final class Builder {
    public Builder() {}

    public Builder setMediaSize(MediaSize mediaSize) {
      throw new RuntimeException("stub");
    }

    public Builder setColorMode(int colorMode) {
      throw new RuntimeException("stub");
    }

    public Builder setDuplexMode(int duplexMode) {
      throw new RuntimeException("stub");
    }

    public PrintAttributes build() {
      throw new RuntimeException("stub");
    }
  }

  public static final class MediaSize {
    public static final MediaSize ISO_A4 = new MediaSize("", "", 0, 0);

    public MediaSize(String id, String label, int widthMils, int heightMils) {}

    public static android.util.ArraySet<MediaSize> getAllPredefinedSizes() {
      throw new RuntimeException("stub");
    }

    public String getId() {
      throw new RuntimeException("stub");
    }

    public int getWidthMils() {
      throw new RuntimeException("stub");
    }

    public int getHeightMils() {
      throw new RuntimeException("stub");
    }

    public MediaSize asLandscape() {
      throw new RuntimeException("stub");
    }

    public boolean isPortrait() {
      throw new RuntimeException("stub");
    }
  }

  public static final class Resolution {
    public Resolution(String id, String label, int horizontalDpi, int verticalDpi) {}

    public int getHorizontalDpi() {
      throw new RuntimeException("stub");
    }

    public int getVerticalDpi() {
      throw new RuntimeException("stub");
    }
  }

  public static final class Margins {
    public Margins(int leftMils, int topMils, int rightMils, int bottomMils) {}

    public int getLeftMils() {
      throw new RuntimeException("stub");
    }

    public int getTopMils() {
      throw new RuntimeException("stub");
    }

    public int getRightMils() {
      throw new RuntimeException("stub");
    }

    public int getBottomMils() {
      throw new RuntimeException("stub");
    }
  }
}
