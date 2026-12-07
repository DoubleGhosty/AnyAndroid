# SQLite 3.50.6, AOSP's copy (external/sqlite, android-17.0.0_r1; public domain:
# see LICENSE and README.md), built with libsqlite's flags from AOSP's
# Android.bp. SQLITE_OS_OTHER: no OS layer of SQLite's own; the bridge
# provides sqlite3_os_init and a VFS over AnyAndroid's virtual file system.
#
# Third-party code: built without the project's warning flags (and -Werror).
add_library(aa_sqlite STATIC sqlite3.c)

target_compile_definitions(aa_sqlite PRIVATE
  # libsqlite's cflags (Android.bp, sqlite-minimal-defaults).
  NDEBUG=1
  HAVE_USLEEP=1
  SQLITE_HAVE_ISNAN
  SQLITE_DEFAULT_JOURNAL_SIZE_LIMIT=1048576
  SQLITE_THREADSAFE=2
  SQLITE_TEMP_STORE=3
  SQLITE_POWERSAFE_OVERWRITE=1
  SQLITE_DEFAULT_FILE_FORMAT=4
  SQLITE_DEFAULT_AUTOVACUUM=1
  SQLITE_ENABLE_DBSTAT_VTAB
  SQLITE_ENABLE_MEMORY_MANAGEMENT=1
  SQLITE_ENABLE_FTS3
  SQLITE_ENABLE_FTS3_BACKWARDS
  SQLITE_ENABLE_FTS4
  SQLITE_OMIT_BUILTIN_TEST
  SQLITE_OMIT_COMPILEOPTION_DIAGS
  SQLITE_OMIT_LOAD_EXTENSION
  SQLITE_DEFAULT_FILE_PERMISSIONS=0600
  SQLITE_SECURE_DELETE
  SQLITE_ENABLE_BATCH_ATOMIC_WRITE
  SQLITE_DEFAULT_LEGACY_ALTER_TABLE
  SQLITE_ALLOW_ROWID_IN_VIEW
  SQLITE_ENABLE_BYTECODE_VTAB
  # As for an Android target (fts3_tokenizer disabled), with AnyAndroid's VFS.
  ANDROID=1
  SQLITE_OS_OTHER=1)

# The bridge's natives include sqlite3.h with the same API.
target_include_directories(aa_sqlite SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

set_target_properties(aa_sqlite PROPERTIES
  C_STANDARD 99
  C_STANDARD_REQUIRED ON
  C_EXTENSIONS ON)
