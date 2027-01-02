package android.speech.tts;

import java.util.Locale;
import java.util.Set;

public class Voice {
  public static final int QUALITY_NORMAL = Stubs.integer();
  public static final int LATENCY_NORMAL = Stubs.integer();

  public Voice(String name, Locale locale, int quality, int latency, boolean requiresNetworkConnection, Set<String> features) {}

  public String getName() {
    throw new RuntimeException("stub");
  }

  public Locale getLocale() {
    throw new RuntimeException("stub");
  }

  public boolean isNetworkConnectionRequired() {
    throw new RuntimeException("stub");
  }
}
