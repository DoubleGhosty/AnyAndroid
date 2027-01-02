package com.anyandroid.stt;

import aa.host.HostRecognizers;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * Which language of the PC's recognizers answers a BCP 47 tag: the same, or, for a tag without a region, one of that language,
 * the default recognizer's before the others. Another region is not the same language: "en-AU" is not heard as "en-US".
 */
final class Languages {
  private Languages() {}

  /** The tag of the PC, or null. */
  static String match(HostRecognizers.Language[] installed, String requested) {
    Locale locale = Locale.forLanguageTag(requested);
    String language = locale.getLanguage(), country = locale.getCountry();
    if (language.isEmpty()) return null;
    String found = null;
    for (HostRecognizers.Language one : installed) {
      Locale l = Locale.forLanguageTag(one.tag);
      if (!l.getLanguage().equals(language)) continue;
      if (l.getCountry().equals(country)) return one.tag;
      if (country.isEmpty() && (found == null || one.isDefault)) found = one.tag;
    }
    return found;
  }

  static List<String> tags(HostRecognizers.Language[] installed) {
    List<String> out = new ArrayList<>();
    for (HostRecognizers.Language one : installed) out.add(one.tag);
    return out;
  }
}
