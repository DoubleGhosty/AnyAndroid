package com.anyandroid.tts;

import aa.host.HostVoices;
import android.speech.tts.TextToSpeech;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.MissingResourceException;
import java.util.Set;
import java.util.TreeSet;

/**
 * The voices of the PC as Android names them. An application keeps the name of a voice: it is made of its language and, as a
 * private subtag, of its own name ("fr-FR-x-hortense"). A voice has no variant of a country's language, so
 * LANG_COUNTRY_VAR_AVAILABLE is never answered.
 */
final class VoiceCatalog {
  static final class Entry {
    final String name;
    final Locale locale;
    /** ISO 639-2 and ISO 3166 alpha-3, as TextToSpeechService speaks; no country is "". */
    final String language, country;
    final HostVoices.Voice voice;

    Entry(String name, Locale locale, String language, String country, HostVoices.Voice voice) {
      this.name = name;
      this.locale = locale;
      this.language = language;
      this.country = country;
      this.voice = voice;
    }
  }

  /** The longest subtag of BCP 47. */
  private static final int SUBTAG = 8;

  final List<Entry> entries = new ArrayList<>();

  private VoiceCatalog(HostVoices.Voice[] voices) {
    // By language and name, whatever the order of Windows: two that would have the same name keep theirs.
    HostVoices.Voice[] sorted = voices.clone();
    Arrays.sort(sorted, (a, b) -> {
      int c = a.language.compareToIgnoreCase(b.language);
      if (c == 0) c = a.name.compareTo(b.name);
      return c != 0 ? c : a.id.compareTo(b.id);
    });
    Set<String> names = new HashSet<>();
    for (HostVoices.Voice v : sorted) {
      Locale locale = Locale.forLanguageTag(v.language).stripExtensions();
      String language = iso3Language(locale.getLanguage());
      if (language.isEmpty()) continue;  // one that Android cannot name
      String prefix = locale.toLanguageTag() + "-x-", own = subtag(v.name), name = prefix + own;
      for (int n = 2; !names.add(name.toLowerCase(Locale.ROOT)); n++) {
        String number = Integer.toString(n);
        name = prefix + own.substring(0, Math.min(own.length(), SUBTAG - number.length())) + number;
      }
      entries.add(new Entry(name, locale, language, iso3Country(locale.getCountry()), v));
    }
  }

  /** Those of now. */
  static VoiceCatalog read() {
    return new VoiceCatalog(HostVoices.list());
  }

  Entry byName(String name) {
    for (Entry e : entries) if (e.name.equalsIgnoreCase(name)) return e;
    return null;
  }

  /** onIsLanguageAvailable. */
  int availability(String lang, String country) {
    String language = iso3Language(lang), region = iso3Country(country);
    int result = TextToSpeech.LANG_NOT_SUPPORTED;
    for (Entry e : entries) {
      if (!e.language.equals(language)) continue;
      if (!region.isEmpty() && region.equals(e.country)) return TextToSpeech.LANG_COUNTRY_AVAILABLE;
      result = TextToSpeech.LANG_AVAILABLE;
    }
    return result;
  }

  /**
   * The voice for a language, null without one: of the country asked for if it has one; then Windows' default, one of the
   * country of the device, the first.
   */
  Entry defaultFor(String lang, String country) {
    String language = iso3Language(lang);
    String region = availability(lang, country) == TextToSpeech.LANG_COUNTRY_AVAILABLE ? iso3Country(country) : null;
    String here = iso3Country(Locale.getDefault().getCountry());
    Entry best = null;
    int rank = 0;
    for (Entry e : entries) {
      if (!e.language.equals(language) || (region != null && !region.equals(e.country))) continue;
      int r = e.voice.isDefault ? 3 : !here.isEmpty() && here.equals(e.country) ? 2 : 1;
      if (r > rank) {
        best = e;
        rank = r;
      }
    }
    return best;
  }

  /** EXTRA_AVAILABLE_VOICES: "fra-FRA", each once; of the languages `asked` for, in the same form or as tags, unless null. */
  ArrayList<String> availableVoices(List<String> asked) {
    Set<String> out = new TreeSet<>();
    for (Entry e : entries) {
      boolean wanted = asked == null;
      if (!wanted) {
        for (String a : asked) {
          String[] parts = a == null ? new String[] {""} : a.split("[-_]");
          String region = parts.length > 1 ? iso3Country(parts[1]) : "";
          wanted |= iso3Language(parts[0]).equals(e.language) && (region.isEmpty() || region.equals(e.country));
        }
      }
      if (wanted) out.add(e.country.isEmpty() ? e.language : e.language + "-" + e.country);
    }
    return new ArrayList<>(out);
  }

  /** ISO 639-2 of a code of two or three letters, or "". */
  static String iso3Language(String code) {
    if (code == null || code.isEmpty()) return "";
    try {
      Locale locale = Locale.forLanguageTag(code.replace('_', '-'));
      return locale.getLanguage().isEmpty() ? "" : locale.getISO3Language().toLowerCase(Locale.ROOT);
    } catch (MissingResourceException e) {
      return "";
    }
  }

  /** ISO 3166 alpha-3 of a code of two or three letters, or "". */
  static String iso3Country(String code) {
    if (code == null || code.isEmpty()) return "";
    if (code.length() == 3) return code.toUpperCase(Locale.ROOT);
    try {
      return Locale.forLanguageTag("und-" + code).getISO3Country().toUpperCase(Locale.ROOT);
    } catch (MissingResourceException e) {
      return "";
    }
  }

  /** The first word of the name that is not its maker's: "Microsoft Hortense" is "hortense". */
  private static String subtag(String name) {
    for (String word : name.toLowerCase(Locale.ROOT).split("[^a-z0-9]+")) {
      if (!word.isEmpty() && !word.equals("microsoft")) return word.substring(0, Math.min(word.length(), SUBTAG));
    }
    return "voice";
  }
}
