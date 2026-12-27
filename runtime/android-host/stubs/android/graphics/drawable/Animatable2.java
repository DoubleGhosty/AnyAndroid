package android.graphics.drawable;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface Animatable2 extends Animatable {
  void registerAnimationCallback(AnimationCallback callback);

  public abstract static class AnimationCallback {
    public void onAnimationStart(Drawable drawable) {}
    public void onAnimationEnd(Drawable drawable) {}
  }
}
