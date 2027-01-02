package android.speech.tts;

/** Values javac cannot copy into the host code (runtime/android-host/README.md). */
final class Stubs {
  static int integer() {
    throw new RuntimeException("stub");
  }

  static String string() {
    throw new RuntimeException("stub");
  }

  private Stubs() {}
}
