package android.graphics;

// Declaration of the framework class for javac only (see ../../../README.md).
public final class RenderEffect {
  RenderEffect() {}

  public static RenderEffect createOffsetEffect(float offsetX, float offsetY) {
    throw new RuntimeException("stub");
  }

  public static RenderEffect createBlurEffect(float radiusX, float radiusY, RenderEffect inputEffect, Shader.TileMode edgeTreatment) {
    throw new RuntimeException("stub");
  }

  public static RenderEffect createChainEffect(RenderEffect outer, RenderEffect inner) {
    throw new RuntimeException("stub");
  }
}
