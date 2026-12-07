#pragma once
// Shared by the SQLite natives (framework_sqlite.cpp) and SQLite's OS layer
// (framework_sqlite_vfs.cpp).
#include "dex-engine/native_registry.h"

namespace aa::bridge {

// The busy wait of SQLite's VFS (xSleep): sleeps about `micros` with the
// runtime lock released when a SQLite native of this thread holds it, so that
// the thread whose connection holds the database lock can go on.
void sqlite_sleep(int micros);

// Links SQLite's OS layer (framework_sqlite_vfs.cpp) into the program: SQLite
// calls sqlite3_os_init, which nothing else names before the SQLite library.
void sqlite_vfs_link();

// The natives of android.database (framework_sqlite.cpp); initializes SQLite.
void register_framework_sqlite(rt::NativeRegistry& r);

}  // namespace aa::bridge
