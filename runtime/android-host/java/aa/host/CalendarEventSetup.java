package aa.host;

import android.content.ContentValues;
import android.net.Uri;

/**
 * Probe of the Calendar e2e (ProcessLauncher --probe): once the week is in the foreground, a
 * local calendar and one event, "Réunion" on Thursday 5 March 2026 from 14:00 to 15:00 UTC, are
 * inserted through the ContentResolver into the system's CalendarProvider (run in the process),
 * as a sync adapter of the LOCAL account would (CALLER_IS_SYNCADAPTER), then read back from its
 * Instances (the expanded occurrence, with the columns Calendar's widget reads). This Calendar
 * (the Kotlin port of AOSP 17) has no editor of its own to create one, and cannot draw one
 * (EventGeometry casts an Int to Float).
 */
public final class CalendarEventSetup {
  private CalendarEventSetup() {}

  public static void run(Object app) throws Exception {
    Object resolver = app.getClass().getMethod("getContentResolver").invoke(app);
    Uri calendars = Uri.parse("content://com.android.calendar/calendars?caller_is_syncadapter=true"
        + "&account_name=local&account_type=LOCAL");
    ContentValues cal = new ContentValues();
    cal.put("account_name", "local");
    cal.put("account_type", "LOCAL");
    cal.put("name", "local");
    cal.put("calendar_displayName", "Agenda");
    cal.put("calendar_color", 0xFF1E88E5);
    cal.put("calendar_access_level", 700);  // CAL_ACCESS_OWNER
    cal.put("ownerAccount", "local");
    cal.put("visible", 1);
    cal.put("sync_events", 1);
    cal.put("calendar_timezone", "UTC");
    Uri calendar = insert(resolver, calendars, cal);
    long calendarId = Long.parseLong(calendar.getLastPathSegment());
    long start = java.time.Instant.parse("2026-03-05T14:00:00Z").toEpochMilli();
    ContentValues event = new ContentValues();
    event.put("calendar_id", calendarId);
    event.put("title", "Réunion");
    event.put("dtstart", start);
    // A recurrence (one occurrence by RRULE, the same by RDATE) with a duration: Calendar's
    // Event.generateEventFromCursor reads RRULE and RDATE as non-null strings (Event.kt), so an
    // event without both stops its loader thread, on a phone too.
    event.put("rrule", "FREQ=DAILY;COUNT=1");
    event.put("rdate", "20260305T140000Z");
    event.put("duration", "PT1H");
    event.put("eventTimezone", "UTC");
    event.put("eventLocation", "Salle 3");
    Uri inserted = insert(resolver, Uri.parse("content://com.android.calendar/events"), event);
    Object c = resolver.getClass().getMethod("query", Uri.class, String[].class, String.class, String[].class, String.class)
        .invoke(resolver, Uri.parse("content://com.android.calendar/instances/when/" + (start - 86_400_000L) + "/"
            + (start + 86_400_000L)), new String[] {"allDay", "begin", "end", "title", "eventLocation", "event_id",
            "startDay", "endDay", "displayColor", "selfAttendeeStatus"}, null, null, null);
    StringBuilder read = new StringBuilder();
    if ((Boolean) c.getClass().getMethod("moveToFirst").invoke(c)) {
      for (int i = 0; i < 10; i++) read.append(i > 0 ? ", " : "").append(c.getClass().getMethod("getString", int.class).invoke(c, i));
    }
    c.getClass().getMethod("close").invoke(c);
    System.out.println("événement inséré : " + (inserted != null) + ", agenda " + (calendarId > 0) + ", relu : " + read);
  }

  private static Uri insert(Object resolver, Uri uri, ContentValues values) throws Exception {
    return (Uri) resolver.getClass().getMethod("insert", Uri.class, ContentValues.class).invoke(resolver, uri, values);
  }
}
