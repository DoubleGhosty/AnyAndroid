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
