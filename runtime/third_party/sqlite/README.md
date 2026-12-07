# SQLite

Moteur de bases de données SQL des applications Android (`android.database.sqlite`) : les natives
de `SQLiteConnection` et de `CursorWindow` du pont l'appellent comme `libandroid_runtime` appelle
`libsqlite` sur un téléphone.

- **Origine** : la copie de SQLite d'Android, <https://android.googlesource.com/platform/external/sqlite>,
  balise `android-17.0.0_r1`, dossier `dist/sqlite-default` (identique à
  `dist/sqlite-autoconf-3500600`), soit SQLite **3.50.6** (`README.version` d'AOSP). L'archive du
  dossier `dist` à cette balise a pour SHA-256
  `6d6d6789c17ed3183d14abf042845d28aab15106f866a2c3e1a3c9854f6590f3` ; `sqlite3.c` a pour
  SHA-256 `76419a9f3346b145b75e5e9a8e783eca1ca66f0192c60baf66bff9932bc0705d` et `sqlite3.h`
  `9029c92d5b0bd7511a9f0674b88475802732b8c0b13e3e299bedb320fe40b35c`.
- **Licence** : domaine public (texte de renonciation dans [LICENSE](LICENSE), le `NOTICE` d'AOSP).
- **Revue** (CONTRIBUTING) : SQLite est maintenu activement, couvert par une suite de tests
  publique très étendue et suivi par AOSP (CPE NVD `cpe:/a:sqlite:sqlite`) ; c'est la version même
  que charge Android 17.
- **Modifications** : aucune. Les correctifs d'Android (`Android.patch`) sont déjà dans
  `sqlite3.c` ; ceux qui touchent bionic (`fdsan`) ne sont pas compilés hors d'Android.
- **Fichiers compilés** : `sqlite3.c` seul (bibliothèque statique `aa_sqlite`), avec les options
  de `libsqlite` dans l'`Android.bp` d'AOSP, plus `ANDROID` (qui retire `fts3_tokenizer`, comme
  sur un téléphone) et `SQLITE_OS_OTHER=1` : SQLite n'a aucun accès direct aux fichiers de
  Windows, il passe par le système de fichiers virtuel d'AnyAndroid (`sqlite3_os_init` est
  fourni par le pont). Sans `SQLITE_ENABLE_ICU` : Android le définit, mais AnyAndroid n'a pas
  ICU4C (ni fonction SQL `icu_load_collation` ni découpeur FTS « icu »).

Pour mettre à jour : reprendre `dist/sqlite-default` d'une nouvelle balise d'AOSP, mettre à jour
ce fichier (version, empreintes) et relancer les tests unitaires et e2e de SQLite.
