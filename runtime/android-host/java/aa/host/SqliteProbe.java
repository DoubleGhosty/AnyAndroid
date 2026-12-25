package aa.host;

import android.content.ContentValues;
import android.database.Cursor;
import android.database.sqlite.SQLiteDatabase;
import java.io.File;
import java.util.ArrayList;
import java.util.List;

/**
 * Self-test of android.database on SQLite: the real SQLiteDatabase, SQLiteConnectionPool,
 * SQLiteCursor and CursorWindow of Android 17, over the bridge's natives and SQLite's VFS
 * (e2e host-sqlite).
 */
public final class SqliteProbe {
  private SqliteProbe() {}

  static void check(String label, java.util.concurrent.Callable<Object> body) {
    String out;
    try {
      out = String.valueOf(body.call());
    } catch (Throwable t) {
      out = t.getClass().getSimpleName() + ": " + t.getMessage();
    }
    System.out.println(label + " : " + out);
  }

  /** A public method of the framework not in the host's declarations (stubs/), by reflection. */
  static Object raw(Object target, String name, Class<?>[] types, Object... args) throws Exception {
    return target.getClass().getMethod(name, types).invoke(target, args);
  }

  static String types(Cursor c) {
    StringBuilder b = new StringBuilder();
    for (int i = 0; i < 4; i++) b.append(c.getType(i));
    return b.toString();
  }

  public static void main(String[] args) throws Exception {
    File dir = new File(System.getProperty("java.io.tmpdir"), "aa-sqlite");
    dir.mkdirs();
    File file = new File(dir, "probe.db");
    file.delete();
    new File(dir, "probe.db-journal").delete();
    SQLiteDatabase db = SQLiteDatabase.openOrCreateDatabase(file, null);
    check("ouverture", () -> "fichier créé " + file.exists() + ", version " + db.getVersion());
    db.setVersion(3);
    db.execSQL("CREATE TABLE t (id INTEGER PRIMARY KEY, name TEXT UNIQUE NOT NULL, score REAL, data BLOB)");
    check("insertions", () -> {
      List<Long> ids = new ArrayList<>();
      String[] names = {"Zoe", "adam", "zoé", "Émile"};
      for (int i = 0; i < names.length; i++) {
        ContentValues v = new ContentValues();
        v.put("name", names[i]);
        v.put("score", Double.valueOf(1.5 * i));
        if (i == 1) v.put("data", new byte[] {1, 2, 3});
        if (i == 2) v.putNull("score");
        ids.add(db.insert("t", null, v));
      }
      ContentValues dup = new ContentValues();
      dup.put("name", "adam");
      return "identifiants " + ids + ", doublon " + db.insert("t", null, dup) + ", version " + db.getVersion();
    });
    check("contrainte", () -> {
      db.execSQL("INSERT INTO t (name) VALUES ('adam')");
      return "acceptée";
    });
    check("erreur de syntaxe", () -> {
      db.execSQL("SELEC 1");
      return "acceptée";
    });
    check("tri LOCALIZED", () -> {
      List<String> out = new ArrayList<>();
      try (Cursor c = db.rawQuery("SELECT name FROM t ORDER BY name COLLATE LOCALIZED", null)) {
        while (c.moveToNext()) out.add(c.getString(0));
      }
      List<String> binary = new ArrayList<>();
      try (Cursor c = db.rawQuery("SELECT name FROM t ORDER BY name", null)) {
        while (c.moveToNext()) binary.add(c.getString(0));
      }
      return out + " (binaire " + binary + ")";
    });
    // REGEXP of SQLite's ICU extension (Android's SQLite has it): the whole text must match; the
    // pattern MediaProvider excludes pending files with; NULL for a NULL text.
    check("REGEXP", () -> {
      try (Cursor c = db.rawQuery("SELECT 'abc' REGEXP 'a.c', 'xabc' REGEXP 'a.c',"
          + " '/sdcard/.pending-1700000000-photo.jpg' REGEXP '.*/\\.pending-(\\d+)-([^/]+)$',"
          + " '/sdcard/photo.jpg' REGEXP '.*/\\.pending-(\\d+)-([^/]+)$', NULL REGEXP 'a'", null)) {
        c.moveToNext();
        return c.getString(0) + " " + c.getString(1) + " " + c.getString(2) + " " + c.getString(3) + " "
            + c.getString(4);
      }
    });
    check("types et conversions", () -> {
      StringBuilder b = new StringBuilder();
      try (Cursor c = db.rawQuery("SELECT id, name, score, data FROM t WHERE id <= ? ORDER BY id", new String[] {"3"})) {
        while (c.moveToNext()) {
          b.append(types(c)).append(' ').append(c.getString(0)).append('/').append(c.getString(2))
              .append('/').append(c.getLong(2)).append('/').append(c.isNull(3) ? "-" : c.getBlob(3).length + "o")
              .append(' ');
        }
      }
      return b.toString().trim();
    });
    check("transaction annulée", () -> {
      db.beginTransaction();
      try {
        db.execSQL("INSERT INTO t (name) VALUES ('fantôme')");
      } finally {
        db.endTransaction();
      }
      try (Cursor c = db.rawQuery("SELECT count(*) FROM t", null)) {
        c.moveToNext();
        return "lignes " + c.getLong(0);
      }
    });
    check("mise à jour et suppression", () -> {
      ContentValues v = new ContentValues();
      v.put("score", Double.valueOf(9));
      int updated = db.update("t", v, "score IS NULL OR score > ?", new String[] {"2"});
      int deleted = db.delete("t", "name = ?", new String[] {"zoé"});
      return "modifiées " + updated + ", supprimées " + deleted;
    });
    check("3000 lignes de 1 Kio", () -> {
      db.execSQL("CREATE TABLE big (id INTEGER PRIMARY KEY, payload TEXT)");
      StringBuilder pad = new StringBuilder();
      for (int i = 0; i < 1024; i++) pad.append((char) ('a' + i % 26));
      db.beginTransaction();
      try {
        for (int i = 1; i <= 3000; i++) db.execSQL("INSERT INTO big (id, payload) VALUES (?, ?)", new Object[] {i, pad.toString()});
        db.setTransactionSuccessful();
      } finally {
        db.endTransaction();
      }
      long sum = 0;
      int rows = 0;
      try (Cursor c = db.rawQuery("SELECT id, payload FROM big ORDER BY id", null)) {
        int count = c.getCount();
        while (c.moveToNext()) {
          sum += c.getLong(0);
          if (c.getString(1).length() == 1024) rows++;
        }
        return "compte " + count + ", lues " + rows + ", somme des id " + sum;
      }
    });
    // SQLiteRawStatement (API 35): binds by index and by name, step, columns of each type, a
    // column outside the row.
    check("instruction brute", () -> {
      db.execSQL("CREATE TABLE raw (n INTEGER, s TEXT, b BLOB, d REAL)");
      db.beginTransaction();
      try {
        Object ins = raw(db, "createRawStatement", new Class<?>[] {String.class}, "INSERT INTO raw VALUES (?1, ?2, ?3, :d)");
        int count = (Integer) raw(ins, "getParameterCount", new Class<?>[0]);
        int index = (Integer) raw(ins, "getParameterIndex", new Class<?>[] {String.class}, ":d");
        String name = (String) raw(ins, "getParameterName", new Class<?>[] {int.class}, 4);
        raw(ins, "bindInt", new Class<?>[] {int.class, int.class}, 1, 7);
        raw(ins, "bindText", new Class<?>[] {int.class, String.class}, 2, "été");
        raw(ins, "bindBlob", new Class<?>[] {int.class, byte[].class, int.class, int.class}, 3, new byte[] {9, 1, 2, 3}, 1, 3);
        raw(ins, "bindDouble", new Class<?>[] {int.class, double.class}, 4, 2.5);
        boolean inserted = (Boolean) raw(ins, "step", new Class<?>[0]);
        raw(ins, "close", new Class<?>[0]);
        Object q = raw(db, "createRawStatement", new Class<?>[] {String.class}, "SELECT n, s, b, d FROM raw");
        boolean row = (Boolean) raw(q, "step", new Class<?>[0]);
        StringBuilder types = new StringBuilder();
        for (int i = 0; i < 4; i++) types.append(raw(q, "getColumnType", new Class<?>[] {int.class}, i));
        byte[] blob = (byte[]) raw(q, "getColumnBlob", new Class<?>[] {int.class}, 2);
        byte[] buffer = new byte[4];
        int read = (Integer) raw(q, "readColumnBlob", new Class<?>[] {int.class, byte[].class, int.class, int.class, int.class}, 2, buffer, 1, 2, 1);
        String outside;
        try {
          raw(q, "getColumnInt", new Class<?>[] {int.class}, 9);
          outside = "aucune erreur";
        } catch (java.lang.reflect.InvocationTargetException e) {
          outside = e.getCause().getClass().getSimpleName() + ": " + e.getCause().getMessage();
        }
        String out = "paramètres " + count + ", :d en " + index + " (" + name + "), insérée " + inserted + ", ligne " + row
            + ", colonnes " + raw(q, "getResultColumnCount", new Class<?>[0]) + " " + raw(q, "getColumnName", new Class<?>[] {int.class}, 1)
            + ", types " + types + ", valeurs " + raw(q, "getColumnLong", new Class<?>[] {int.class}, 0) + " "
            + raw(q, "getColumnText", new Class<?>[] {int.class}, 1) + " " + java.util.Arrays.toString(blob) + " "
            + raw(q, "getColumnDouble", new Class<?>[] {int.class}, 3) + ", tampon " + read + " " + java.util.Arrays.toString(buffer)
            + ", suivante " + raw(q, "step", new Class<?>[0]) + ", colonne 9 : " + outside;
        raw(q, "close", new Class<?>[0]);
        db.setTransactionSuccessful();
        return out;
      } finally {
        db.endTransaction();
      }
    });
    // An empty array is a blob of zero bytes and not NULL (the WorkSpec table of WorkManager has
    // such ones in NOT NULL columns), whether SQLiteConnection or SQLiteRawStatement binds it.
    check("blob vide", () -> {
      db.execSQL("CREATE TABLE empty (id INTEGER PRIMARY KEY, b BLOB NOT NULL, n BLOB)");
      db.execSQL("INSERT OR IGNORE INTO empty (id, b, n) VALUES (1, ?, NULL)", new Object[] {new byte[0]});
      ContentValues v = new ContentValues();
      v.put("id", 2);
      v.put("b", new byte[0]);
      long id = db.insert("empty", null, v);
      StringBuilder out = new StringBuilder("identifiant " + id);
      db.beginTransaction();
      try {
        Object ins = raw(db, "createRawStatement", new Class<?>[] {String.class}, "INSERT OR IGNORE INTO empty VALUES (3, ?1, NULL)");
        raw(ins, "bindBlob", new Class<?>[] {int.class, byte[].class}, 1, new byte[0]);
        raw(ins, "step", new Class<?>[0]);
        raw(ins, "close", new Class<?>[0]);
        Object q = raw(db, "createRawStatement", new Class<?>[] {String.class}, "SELECT b, n FROM empty WHERE id = 3");
        out.append(", brute ").append(raw(q, "step", new Class<?>[0])).append(' ')
            .append(java.util.Arrays.toString((byte[]) raw(q, "getColumnBlob", new Class<?>[] {int.class}, 0))).append(' ')
            .append(java.util.Arrays.toString((byte[]) raw(q, "getColumnBlob", new Class<?>[] {int.class}, 1)));
        raw(q, "close", new Class<?>[0]);
        db.setTransactionSuccessful();
      } finally {
        db.endTransaction();
      }
      try (Cursor c = db.rawQuery("SELECT id, typeof(b), length(b), b, n FROM empty ORDER BY id", null)) {
        while (c.moveToNext()) {
          out.append(", ligne ").append(c.getLong(0)).append(' ').append(c.getString(1)).append(' ').append(c.getLong(2))
              .append(' ').append(java.util.Arrays.toString(c.getBlob(3))).append(' ')
              .append(java.util.Arrays.toString(c.getBlob(4)));
        }
      }
      return out.toString();
    });
    db.close();
    check("réouverture", () -> {
      SQLiteDatabase again = SQLiteDatabase.openOrCreateDatabase(file, null);
      try (Cursor c = again.rawQuery("SELECT count(*) FROM t", null)) {
        c.moveToNext();
        return "version " + again.getVersion() + ", lignes " + c.getLong(0);
      } finally {
        again.close();
      }
    });
  }
}
