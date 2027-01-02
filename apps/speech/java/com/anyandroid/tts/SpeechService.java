package com.anyandroid.tts;

import aa.host.HostVoices;
import android.speech.tts.SynthesisCallback;
import android.speech.tts.SynthesisRequest;
import android.speech.tts.TextToSpeech;
import android.speech.tts.TextToSpeechService;
import android.speech.tts.Voice;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.Set;

/**
 * The speech engine of the device: Android's TextToSpeechService, which queues, plays, writes files and tells the application,
 * on the voices of the PC (HostVoices). Each text is said whole by Windows, then handed over with the place of each word.
 */
public final class SpeechService extends TextToSpeechService {
  /** Android's 100 is the voice's own rate and pitch. */
  private static final double NORMAL = 100;
  private static final double TICKS_PER_SECOND = 10_000_000;

  private volatile VoiceCatalog catalog;
  private volatile String[] language = {"", "", ""};
  /** The text being said, from 1 (HostVoices.synthesize). */
  private int current;

  private VoiceCatalog catalog() {
    VoiceCatalog c = catalog;
    if (c == null) catalog = c = VoiceCatalog.read();
    return c;
  }

  @Override
  protected int onIsLanguageAvailable(String lang, String country, String variant) {
    return catalog().availability(lang, country);
  }

  @Override
  protected String[] onGetLanguage() {
    return language.clone();
  }

  @Override
  protected int onLoadLanguage(String lang, String country, String variant) {
    int availability = catalog().availability(lang, country);
    if (availability >= TextToSpeech.LANG_AVAILABLE) {
      boolean there = availability == TextToSpeech.LANG_COUNTRY_AVAILABLE;
      language = new String[] {VoiceCatalog.iso3Language(lang), there ? VoiceCatalog.iso3Country(country) : "", ""};
    }
    return availability;
  }

  /** Nothing leaves the PC. */
  private static Set<String> features() {
    return Collections.singleton(TextToSpeech.Engine.KEY_FEATURE_EMBEDDED_SYNTHESIS);
  }

  @Override
  protected Set<String> onGetFeaturesForLanguage(String lang, String country, String variant) {
    return catalog().availability(lang, country) >= TextToSpeech.LANG_AVAILABLE ? features() : Collections.emptySet();
  }

  @Override
  public List<Voice> onGetVoices() {
    catalog = null;  // one may have been installed in Windows
    List<Voice> out = new ArrayList<>();
    for (VoiceCatalog.Entry e : catalog().entries) {
      out.add(new Voice(e.name, e.locale, Voice.QUALITY_NORMAL, Voice.LATENCY_NORMAL, false, features()));
    }
    return out;
  }

  @Override
  public String onGetDefaultVoiceNameFor(String lang, String country, String variant) {
    VoiceCatalog.Entry e = catalog().defaultFor(lang, country);
    return e == null ? null : e.name;
  }

  @Override
  public int onIsValidVoiceName(String voiceName) {
    return catalog().byName(voiceName) != null ? TextToSpeech.SUCCESS : TextToSpeech.ERROR;
  }

  @Override
  public int onLoadVoice(String voiceName) {
    VoiceCatalog.Entry e = catalog().byName(voiceName);
    if (e == null) return TextToSpeech.ERROR;
    language = new String[] {e.language, e.country, ""};
    return TextToSpeech.SUCCESS;
  }

  /** On another thread than onSynthesizeText, maybe before it: its callback already says "stopped" then. */
  @Override
  protected synchronized void onStop() {
    HostVoices.cancel(current);
  }

  @Override
  protected void onSynthesizeText(SynthesisRequest request, SynthesisCallback callback) {
    int number;
    synchronized (this) {
      number = ++current;
    }
    VoiceCatalog.Entry voice = catalog().byName(request.getVoiceName());
    if (voice == null) voice = catalog().defaultFor(request.getLanguage(), request.getCountry());
    if (voice == null) {
      fail(callback, TextToSpeech.ERROR_INVALID_REQUEST, "no voice for " + request.getLanguage() + "-" + request.getCountry());
      return;
    }
    String text = request.getCharSequenceText().toString();
    HostVoices.Speech speech = HostVoices.synthesize(number, text, voice.voice.id, request.getSpeechRate() / NORMAL,
        request.getPitch() / NORMAL);
    switch (speech.status) {
      case HostVoices.DONE:
        try {
          deliver(callback, speech, new WavSound(speech.wav), text.length());
        } catch (IllegalArgumentException e) {
          fail(callback, TextToSpeech.ERROR_SYNTHESIS, e.getMessage());
        }
        return;
      case HostVoices.CANCELLED:
        return;  // the callback has told the application
      case HostVoices.NO_SUCH_VOICE:
        catalog = null;  // removed from Windows
        fail(callback, TextToSpeech.ERROR_SYNTHESIS, "no voice " + voice.name);
        return;
      case HostVoices.UNSUPPORTED:
        fail(callback, TextToSpeech.ERROR_INVALID_REQUEST, "this Windows changes neither the rate nor the pitch");
        return;
      default:
        fail(callback, TextToSpeech.ERROR_SYNTHESIS, speech.why);
    }
  }

  private static void fail(SynthesisCallback callback, int error, String why) {
    System.err.println("W/SpeechService: [AnyAndroid] " + why);
    callback.error(error);
    callback.done();
  }

  /** The sound in the pieces the callback takes, each word being announced before the piece it starts in. */
  private static void deliver(SynthesisCallback callback, HostVoices.Speech speech, WavSound sound, int characters) {
    if (callback.start(sound.sampleRate, sound.encoding, sound.channels) == TextToSpeech.SUCCESS) {
      int[][] words = words(speech.words, sound, characters);
      int piece = Math.max(callback.getMaxBufferSize() / sound.frameSize, 1) * sound.frameSize;
      int next = 0;
      for (int at = 0; at < sound.length; at += piece) {
        int size = Math.min(piece, sound.length - at);
        for (; next < words.length && words[next][0] < (at + size) / sound.frameSize; next++) {
          callback.rangeStart(words[next][0], words[next][1], words[next][2]);
        }
        if (callback.audioAvailable(speech.wav, sound.offset + at, size) != TextToSpeech.SUCCESS) break;
      }
    }
    callback.done();  // stopped or refused, it says so
  }

  /** {frame, first character, the one after the last} of the words that are in the text and in the sound, in order. */
  private static int[][] words(long[] flat, WavSound sound, int characters) {
    List<int[]> out = new ArrayList<>();
    for (int i = 0; i + 2 < flat.length; i += 3) {
      long first = flat[i + 1], end = flat[i + 2];
      double frame = flat[i] * (double) sound.sampleRate / TICKS_PER_SECOND;
      if (first < 0 || end <= first || end > characters || frame < 0 || frame >= sound.frames()) continue;
      out.add(new int[] {(int) frame, (int) first, (int) end});
    }
    int[][] words = out.toArray(new int[0][]);
    Arrays.sort(words, (a, b) -> Integer.compare(a[0], b[0]));
    return words;
  }
}
