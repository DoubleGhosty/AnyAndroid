package aa.host;

import java.text.DateFormat;
import java.util.Calendar;
import java.util.Date;
import java.util.Locale;
import java.util.TimeZone;
import java.util.logging.Handler;
import java.util.logging.Logger;

/**
 * The device's language and time zone as an application finds them (e2e process-region), run in the
 * process of platform-demo once its activity is in the foreground (ProcessLauncher --probe):
 * Locale and TimeZone's defaults, the configuration of its resources and a string of the framework
 * in that language, dates of java.text, of java.time and of android.text.format, and what
 * RuntimeInit gives every process (http.agent, java.util.logging in the log, the types of files).
 */
public final class RegionProbe {
  private RegionProbe() {}

  private static void say(String what, Object value) {
    // The spaces of a formatted time: narrow, no-break.
    System.out.println("réglages : " + what + " : " + String.valueOf(value).replace('\u202f', ' ').replace('\u00a0', ' '));
  }

  public static void run(Object app) {
    Date summer = new Date(1782907200000L), winter = new Date(1798113600000L);  // 12:00 UTC
    say("langue", Locale.getDefault().toLanguageTag());
    say("fuseau", TimeZone.getDefault().getID());
    Object resources = Reflect.call(app, "getResources");
    Object configuration = Reflect.call(resources, "getConfiguration");
    say("configuration", Reflect.call(Reflect.call(configuration, "getLocales"), "toLanguageTags"));
    int cancel = (Integer) Reflect.getStatic(Reflect.type("android.R$string"), "cancel");
    say("annuler", Reflect.call(resources, "getString", cancel));
    DateFormat format = DateFormat.getDateTimeInstance(DateFormat.FULL, DateFormat.LONG);
    say("été", format.format(summer));
    say("hiver", format.format(winter));
    say("java.time", java.time.ZonedDateTime.ofInstant(summer.toInstant(), java.time.ZoneId.systemDefault()));
    Class<?> dates = Reflect.type("android.text.format.DateFormat");
    say("24 heures", Reflect.callStatic(dates, "is24HourFormat", app));
    say("heure", ((DateFormat) Reflect.callStatic(dates, "getTimeFormat", app)).format(summer));
    say("premier jour", Calendar.getInstance().getFirstDayOfWeek());
    say("nombre", String.format("%,.2f", 1234567.891));
    say("http.agent", System.getProperty("http.agent"));
    for (Handler h : Logger.getLogger("").getHandlers()) say("journal", h.getClass().getName());
    Object types = Reflect.callStatic(Reflect.type("android.webkit.MimeTypeMap"), "getSingleton");
    StringBuilder line = new StringBuilder();
    for (String extension : new String[] {"png", "mp4", "apk", "docx", "inconnu"}) {
      line.append(extension).append(" = ").append(Reflect.call(types, "getMimeTypeFromExtension", extension)).append(", ");
    }
    say("types de fichiers", line.append("image/webp = ").append(Reflect.call(types, "getExtensionFromMimeType", "image/webp")));
  }
}
