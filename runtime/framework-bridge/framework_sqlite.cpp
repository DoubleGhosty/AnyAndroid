// android.database natives on SQLite 3.50.6 (runtime/third_party/sqlite),
// each signature checked against the framework.jar of Android 17:
// - CursorWindow: libs/androidfw/CursorWindow.cpp and
//   core/jni/android_database_CursorWindow.cpp of android-17.0.0_r1 (the
//   window's layout: field slots of 16 bytes from the end, strings and blobs
//   from the start, 4-byte aligned; inline 16 KiB first, then the requested
//   size, as maybeInflate does with ashmem);
// - SQLiteConnection: core/jni/android_database_SQLiteConnection.cpp (open
//   flags, busy timeout of 2.5 s, statements, bindings, executeForCursorWindow
//   with its retries and "Row too big" rule, cancellation);
// - SQLiteGlobal: sqliteInitialize (multithread, soft heap limit of 8 MiB, the
//   log callback);
// - throw_sqlite3_exception of android_database_SQLiteCommon.cpp (exception
//   class per primary result code, message "<sqlite message> (code N NAME): <message>").
//
// Parcelled windows (nativeWriteToParcel, nativeCreateFromParcel: cursors of a
// provider of another process, ADR-011) use writeToParcel's layout: name, rows,
// columns, size, isAshmem, then the window compacted (strings and blobs, then
// the slots). Without a general ashmem yet, a window inflated past 16 KiB
// travels compacted too (Android: its ashmem descriptor); a window read from a
// parcel is read-only, as Android's.
//
// Not done (unbound, so an UnsatisfiedLinkError names them):
// nativeExecuteForBlobFileDescriptor (ashmem), aggregate functions,
// nativeGetDbConfig. Android's SQL functions: _DELETE_FILE and the ICU extension's REGEXP
// only (PHONE_NUMBERS_EQUAL and _PHONE_NUMBER_STRIPPED_REVERSED, used by the
// contacts provider, are not ported); the LOCALIZED and UNICODE collations
// compare with ICU4J's Collator (Android: ICU4C's ucol_strcoll, same rules).
#include <sqlite3.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "common/clock.h"
#include "common/log.h"
#include "common/text.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/sqlite_bridge.h"
#include "regex/regex.h"
#include "vfs/vfs.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

// The runtime of the SQLite native running on this thread, for SQLite's
// callbacks (collators, custom functions, busy waits). A plain pointer:
// MinGW allows no thread_local object with a destructor.
thread_local Runtime* t_runtime = nullptr;

struct SqliteScope {
  Runtime* previous;
  explicit SqliteScope(Runtime& rt) : previous(t_runtime) { t_runtime = &rt; }
  ~SqliteScope() { t_runtime = previous; }
};

// --- throw_sqlite3_exception (android_database_SQLiteCommon.cpp) ------------

const std::map<int, const char*>& error_names() {
  static const auto* m = new std::map<int, const char*>{
      {4, "SQLITE_ABORT"}, {23, "SQLITE_AUTH"}, {5, "SQLITE_BUSY"}, {14, "SQLITE_CANTOPEN"},
      {19, "SQLITE_CONSTRAINT"}, {11, "SQLITE_CORRUPT"}, {101, "SQLITE_DONE"}, {16, "SQLITE_EMPTY"},
      {1, "SQLITE_ERROR"}, {24, "SQLITE_FORMAT"}, {13, "SQLITE_FULL"}, {2, "SQLITE_INTERNAL"},
      {9, "SQLITE_INTERRUPT"}, {10, "SQLITE_IOERR"}, {6, "SQLITE_LOCKED"}, {20, "SQLITE_MISMATCH"},
      {21, "SQLITE_MISUSE"}, {22, "SQLITE_NOLFS"}, {7, "SQLITE_NOMEM"}, {26, "SQLITE_NOTADB"},
      {12, "SQLITE_NOTFOUND"}, {27, "SQLITE_NOTICE"}, {0, "SQLITE_OK"}, {3, "SQLITE_PERM"},
      {15, "SQLITE_PROTOCOL"}, {25, "SQLITE_RANGE"}, {8, "SQLITE_READONLY"}, {100, "SQLITE_ROW"},
      {17, "SQLITE_SCHEMA"}, {18, "SQLITE_TOOBIG"}, {28, "SQLITE_WARNING"}, {516, "SQLITE_ABORT_ROLLBACK"},
      {261, "SQLITE_BUSY_RECOVERY"}, {517, "SQLITE_BUSY_SNAPSHOT"}, {1038, "SQLITE_CANTOPEN_CONVPATH"},
      {782, "SQLITE_CANTOPEN_FULLPATH"}, {526, "SQLITE_CANTOPEN_ISDIR"}, {270, "SQLITE_CANTOPEN_NOTEMPDIR"},
      {275, "SQLITE_CONSTRAINT_CHECK"}, {531, "SQLITE_CONSTRAINT_COMMITHOOK"},
      {787, "SQLITE_CONSTRAINT_FOREIGNKEY"}, {1043, "SQLITE_CONSTRAINT_FUNCTION"},
      {1299, "SQLITE_CONSTRAINT_NOTNULL"}, {1555, "SQLITE_CONSTRAINT_PRIMARYKEY"},
      {2579, "SQLITE_CONSTRAINT_ROWID"}, {1811, "SQLITE_CONSTRAINT_TRIGGER"}, {2067, "SQLITE_CONSTRAINT_UNIQUE"},
      {2323, "SQLITE_CONSTRAINT_VTAB"}, {267, "SQLITE_CORRUPT_VTAB"}, {3338, "SQLITE_IOERR_ACCESS"},
      {2826, "SQLITE_IOERR_BLOCKED"}, {3594, "SQLITE_IOERR_CHECKRESERVEDLOCK"}, {4106, "SQLITE_IOERR_CLOSE"},
      {6666, "SQLITE_IOERR_CONVPATH"}, {2570, "SQLITE_IOERR_DELETE"}, {5898, "SQLITE_IOERR_DELETE_NOENT"},
      {4362, "SQLITE_IOERR_DIR_CLOSE"}, {1290, "SQLITE_IOERR_DIR_FSYNC"}, {1802, "SQLITE_IOERR_FSTAT"},
      {1034, "SQLITE_IOERR_FSYNC"}, {6410, "SQLITE_IOERR_GETTEMPPATH"}, {3850, "SQLITE_IOERR_LOCK"},
      {6154, "SQLITE_IOERR_MMAP"}, {3082, "SQLITE_IOERR_NOMEM"}, {2314, "SQLITE_IOERR_RDLOCK"},
      {266, "SQLITE_IOERR_READ"}, {5642, "SQLITE_IOERR_SEEK"}, {5130, "SQLITE_IOERR_SHMLOCK"},
      {5386, "SQLITE_IOERR_SHMMAP"}, {4618, "SQLITE_IOERR_SHMOPEN"}, {4874, "SQLITE_IOERR_SHMSIZE"},
      {522, "SQLITE_IOERR_SHORT_READ"}, {1546, "SQLITE_IOERR_TRUNCATE"}, {2058, "SQLITE_IOERR_UNLOCK"},
      {778, "SQLITE_IOERR_WRITE"}, {262, "SQLITE_LOCKED_SHAREDCACHE"}, {539, "SQLITE_NOTICE_RECOVER_ROLLBACK"},
      {283, "SQLITE_NOTICE_RECOVER_WAL"}, {256, "SQLITE_OK_LOAD_PERMANENTLY"}, {520, "SQLITE_READONLY_CANTLOCK"},
      {1032, "SQLITE_READONLY_DBMOVED"}, {264, "SQLITE_READONLY_RECOVERY"}, {776, "SQLITE_READONLY_ROLLBACK"},
      {284, "SQLITE_WARNING_AUTOINDEX"},
  };
  return *m;
}

[[noreturn]] void throw_sqlite3(Runtime& rt, int errcode, const char* sqlite_message, const char* message) {
  const char* cls;
  switch (errcode & 0xff) {
    case SQLITE_IOERR: cls = "Landroid/database/sqlite/SQLiteDiskIOException;"; break;
    case SQLITE_CORRUPT:
    case SQLITE_NOTADB: cls = "Landroid/database/sqlite/SQLiteDatabaseCorruptException;"; break;
    case SQLITE_CONSTRAINT: cls = "Landroid/database/sqlite/SQLiteConstraintException;"; break;
    case SQLITE_ABORT: cls = "Landroid/database/sqlite/SQLiteAbortException;"; break;
    case SQLITE_DONE:
      cls = "Landroid/database/sqlite/SQLiteDoneException;";
      sqlite_message = nullptr;
      break;
    case SQLITE_FULL: cls = "Landroid/database/sqlite/SQLiteFullException;"; break;
    case SQLITE_MISUSE: cls = "Landroid/database/sqlite/SQLiteMisuseException;"; break;
    case SQLITE_PERM: cls = "Landroid/database/sqlite/SQLiteAccessPermException;"; break;
    case SQLITE_BUSY: cls = "Landroid/database/sqlite/SQLiteDatabaseLockedException;"; break;
    case SQLITE_LOCKED: cls = "Landroid/database/sqlite/SQLiteTableLockedException;"; break;
    case SQLITE_READONLY: cls = "Landroid/database/sqlite/SQLiteReadOnlyDatabaseException;"; break;
    case SQLITE_CANTOPEN: cls = "Landroid/database/sqlite/SQLiteCantOpenDatabaseException;"; break;
    case SQLITE_TOOBIG: cls = "Landroid/database/sqlite/SQLiteBlobTooBigException;"; break;
    case SQLITE_RANGE: cls = "Landroid/database/sqlite/SQLiteBindOrColumnIndexOutOfRangeException;"; break;
    case SQLITE_NOMEM: cls = "Landroid/database/sqlite/SQLiteOutOfMemoryException;"; break;
    case SQLITE_MISMATCH: cls = "Landroid/database/sqlite/SQLiteDatatypeMismatchException;"; break;
    case SQLITE_INTERRUPT: cls = "Landroid/os/OperationCanceledException;"; break;
    default: cls = "Landroid/database/sqlite/SQLiteException;"; break;
  }
  if (sqlite_message) {
    std::string full = sqlite_message;
    auto it = error_names().find(errcode);
    std::string code = std::to_string(errcode) + (it != error_names().end() ? std::string(" ") + it->second : "");
    full += " (code " + code + ")";
    if (message) full += std::string(": ") + message;
    rt.throw_new(cls, full);
  }
  rt.throw_new(cls, message ? message : "");
}

[[noreturn]] void throw_sqlite3(Runtime& rt, sqlite3* db, const char* message = nullptr) {
  if (db) throw_sqlite3(rt, sqlite3_extended_errcode(db), sqlite3_errmsg(db), message);
  throw_sqlite3(rt, SQLITE_OK, "unknown error", message);
}

[[noreturn]] void throw_sqlite3(Runtime& rt, const char* message) { throw_sqlite3(rt, nullptr, message); }

// --- CursorWindow (libs/androidfw/CursorWindow.cpp) -------------------------

constexpr uint32_t kInlineSize = 16384;
constexpr uint32_t kSlotShift = 4;
constexpr uint32_t kSlotSizeBytes = 1u << kSlotShift;
enum FieldType : int32_t { kFieldNull = 0, kFieldInteger = 1, kFieldFloat = 2, kFieldString = 3, kFieldBlob = 4 };
enum Status { kOk = 0, kNoMemory = 1, kBadValue = 2, kInvalidOperation = 3 };

#pragma pack(push, 1)
struct FieldSlot {
  int32_t type;
  union {
    double d;
    int64_t l;
    struct {
      uint32_t offset;
      uint32_t size;
    } buffer;
  } data;
};
#pragma pack(pop)
static_assert(sizeof(FieldSlot) <= kSlotSizeBytes, "FieldSlot fits a slot");

struct Window {
  std::mutex lock;
  std::string name;
  std::vector<uint8_t> data;
  uint32_t size = 0;
  uint32_t inflated_size = 0;
  uint32_t alloc_offset = 0;
  uint32_t slots_offset = 0;
  uint32_t num_rows = 0;
  uint32_t num_columns = 0;
  // mReadOnly: a window that came from another process.
  bool read_only = false;

  void clear() {
    alloc_offset = 0;
    slots_offset = size;
    num_rows = 0;
    num_columns = 0;
  }
  uint32_t size_of_slots() const { return size - slots_offset; }

  // maybeInflate: from the inline size to the requested one (ashmem on Android).
  bool maybe_inflate() {
    if (read_only || size == inflated_size) return false;
    std::vector<uint8_t> grown(inflated_size, 0);
    uint32_t slots = size_of_slots();
    uint32_t new_slots_offset = inflated_size - slots;
    std::memcpy(grown.data(), data.data(), alloc_offset);
    std::memcpy(grown.data() + new_slots_offset, data.data() + slots_offset, slots);
    data = std::move(grown);
    size = inflated_size;
    slots_offset = new_slots_offset;
    return true;
  }

  Status set_num_columns(uint32_t n) {
    if (read_only) return kInvalidOperation;
    if ((num_columns > 0 || num_rows > 0) && num_columns != n) return kInvalidOperation;
    num_columns = n;
    return kOk;
  }

  Status alloc_row() {
    if (read_only) return kInvalidOperation;
    size_t bytes = size_t(num_columns) * kSlotSizeBytes;
    int64_t new_offset = int64_t(slots_offset) - int64_t(bytes);
    if (new_offset < int64_t(alloc_offset)) {
      maybe_inflate();
      new_offset = int64_t(slots_offset) - int64_t(bytes);
      if (new_offset < int64_t(alloc_offset)) return kNoMemory;
    }
    std::memset(data.data() + new_offset, 0, bytes);
    slots_offset = uint32_t(new_offset);
    num_rows++;
    return kOk;
  }

  Status free_last_row() {
    if (read_only) return kInvalidOperation;
    size_t new_offset = slots_offset + size_t(num_columns) * kSlotSizeBytes;
    if (new_offset > size) return kNoMemory;
    slots_offset = uint32_t(new_offset);
    num_rows--;
    return kOk;
  }

  Status alloc(size_t bytes, uint32_t* out) {
    if (read_only) return kInvalidOperation;
    size_t aligned = (bytes + 3) & ~size_t(3);
    size_t new_offset = alloc_offset + aligned;
    if (new_offset > slots_offset) {
      maybe_inflate();
      new_offset = alloc_offset + aligned;
      if (new_offset > slots_offset) return kNoMemory;
    }
    *out = alloc_offset;
    alloc_offset = uint32_t(new_offset);
    return kOk;
  }

  // getFieldSlot: slots are laid out downwards from the end of the window.
  FieldSlot* field_slot(uint32_t row, uint32_t column) {
    int64_t at = int64_t(size) - kSlotSizeBytes - ((int64_t(row) * num_columns + column) << kSlotShift);
    if (column >= num_columns || at < int64_t(slots_offset) || at > int64_t(size) - kSlotSizeBytes) return nullptr;
    return reinterpret_cast<FieldSlot*>(data.data() + at);
  }

  const uint8_t* buffer_of(const FieldSlot* s) const {
    uint64_t end = uint64_t(s->data.buffer.offset) + s->data.buffer.size;
    if (s->data.buffer.offset > size || end > size) return nullptr;
    return data.data() + s->data.buffer.offset;
  }

  Status put_blob_or_string(uint32_t row, uint32_t column, const void* value, size_t bytes, int32_t type) {
    if (read_only) return kInvalidOperation;
    if (!field_slot(row, column)) return kBadValue;
    uint32_t offset;
    if (alloc(bytes, &offset)) return kNoMemory;
    if (bytes) std::memcpy(data.data() + offset, value, bytes);
    FieldSlot* s = field_slot(row, column);  // the window may have grown
    s->type = type;
    s->data.buffer.offset = offset;
    s->data.buffer.size = uint32_t(bytes);
    return kOk;
  }
  Status put_long(uint32_t row, uint32_t column, int64_t v) {
    if (read_only) return kInvalidOperation;
    FieldSlot* s = field_slot(row, column);
    if (!s) return kBadValue;
    s->type = kFieldInteger;
    s->data.l = v;
    return kOk;
  }
  Status put_double(uint32_t row, uint32_t column, double v) {
    if (read_only) return kInvalidOperation;
    FieldSlot* s = field_slot(row, column);
    if (!s) return kBadValue;
    s->type = kFieldFloat;
    s->data.d = v;
    return kOk;
  }
  Status put_null(uint32_t row, uint32_t column) {
    if (read_only) return kInvalidOperation;
    FieldSlot* s = field_slot(row, column);
    if (!s) return kBadValue;
    s->type = kFieldNull;
    s->data.buffer.offset = 0;
    s->data.buffer.size = 0;
    return kOk;
  }
};

// Kind tags: unique across the runtime (tests/check_handle_kinds.cmake).
HandleTable<Window>& windows() {
  static auto* t = new HandleTable<Window>(0x1132);  // never destroyed
  return *t;
}

std::shared_ptr<Window> window(Runtime& rt, int64_t h) {
  auto w = windows().get(h);
  if (!w) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] CursorWindow invalide");
  return w;
}

[[noreturn]] void throw_row_col(Runtime& rt, int32_t row, int32_t column) {
  rt.throw_new("Ljava/lang/IllegalStateException;",
               "Couldn't read row " + std::to_string(row) + ", col " + std::to_string(column) +
                   " from CursorWindow.  Make sure the Cursor is initialized correctly before accessing data from it.");
}

[[noreturn]] void throw_unknown_type(Runtime& rt, int32_t type) {
  rt.throw_new("Ljava/lang/IllegalStateException;", "UNKNOWN type " + std::to_string(type));
}

std::string format_long(int64_t v) { return std::to_string(v); }

std::string format_double(double v) {
  char buf[32];
  std::snprintf(buf, sizeof buf, "%g", v);
  return buf;
}

// --- SQLiteConnection --------------------------------------------------------

// SQLiteConnection's open flags (SQLiteDatabase.java).
constexpr int32_t kOpenReadOnly = 0x00000001;
constexpr int32_t kNoDoubleQuotedStrs = 0x00000020;
constexpr int32_t kCreateIfNecessary = 0x10000000;
constexpr int kBusyTimeoutMs = 2500;

struct Connection {
  sqlite3* db = nullptr;
  int32_t open_flags = 0;
  std::string path, label;
  sqlite3_stmt* table_query = nullptr;
  volatile bool canceled = false;
};

struct Statement {
  sqlite3_stmt* stmt = nullptr;
};

HandleTable<Connection>& connections() {
  static auto* t = new HandleTable<Connection>(0x1130);  // never destroyed
  return *t;
}

HandleTable<Statement>& statements() {
  static auto* t = new HandleTable<Statement>(0x1131);  // never destroyed
  return *t;
}

std::shared_ptr<Connection> connection(Runtime& rt, int64_t h) {
  auto c = connections().get(h);
  if (!c) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] SQLiteConnection invalide");
  return c;
}

sqlite3_stmt* statement(Runtime& rt, int64_t h) {
  auto s = statements().get(h);
  if (!s) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] instruction SQLite invalide");
  return s->stmt;
}

// What sqlite3_bind_blob takes for these bytes: never null, which it would read as SQL NULL (an
// empty Java array has an address on Android, an empty std::vector has none).
const void* blob_pointer(const std::vector<uint8_t>& v) { return v.empty() ? static_cast<const void*>("") : v.data(); }

std::u16string java_string(Runtime& rt, Handle h) {
  if (h == kNull) rt.throw_npe({});
  return rt.string_value(h);
}

// sqliteProgressHandlerCallback: a canceled connection interrupts its statement.
int progress_callback(void* data) { return static_cast<Connection*>(data)->canceled ? 1 : 0; }

void log_callback(void*, int err, const char* msg) {
  int type = err & 255;
  if (type == 0 || type == SQLITE_CONSTRAINT || type == SQLITE_SCHEMA || type == SQLITE_NOTICE ||
      err == SQLITE_WARNING_AUTOINDEX) {
    return;  // verbose only
  }
  std::string line = "(" + std::to_string(err) + ") " + (msg ? msg : "");
  if (type == SQLITE_WARNING) {
    log::warn("SQLiteLog", line);
  } else {
    log::error("SQLiteLog", line);
  }
}

// The LOCALIZED and UNICODE collations: ICU's collator for a locale (ucol_open
// on Android, ICU4J's Collator here), comparing UTF-8 strings.
struct JavaCollator {
  rt::GlobalRef collator;
};

int collate(void* data, int len_a, const void* a, int len_b, const void* b) {
  Runtime* rt = t_runtime;
  if (!rt) return 0;
  auto* c = static_cast<JavaCollator*>(data);
  try {
    Handle sa = rt->new_string(text::utf8_to_utf16(std::string_view(static_cast<const char*>(a), size_t(len_a))));
    rt::GlobalRef keep(*rt, sa);
    Handle sb = rt->new_string(text::utf8_to_utf16(std::string_view(static_cast<const char*>(b), size_t(len_b))));
    rt::GlobalRef keep_b(*rt, sb);
    return int32_t(rt->call_virtual(c->collator.get(), "compare", "(Ljava/lang/String;Ljava/lang/String;)I", {sa, sb}));
  } catch (const rt::JavaThrow&) {
    return 0;  // no exception may cross SQLite's frames
  }
}

void collator_destroy(void* data) { delete static_cast<JavaCollator*>(data); }

// `primary`: ucol_setAttribute(UCOL_STRENGTH, UCOL_PRIMARY), as register_localized_collators
// does for LOCALIZED and PHONEBOOK (letters compare equal whatever their accents and case).
int register_collator(Runtime& rt, sqlite3* db, const char* name, const std::string& locale, bool primary = false) {
  // ucol_open(NULL) for UNICODE: the default locale.
  Handle loc = locale.empty()
                   ? Handle(rt.call_static("Landroid/icu/util/ULocale;", "getDefault", "()Landroid/icu/util/ULocale;"))
                   : Handle(rt.call_static("Landroid/icu/util/ULocale;", "createCanonical",
                                           "(Ljava/lang/String;)Landroid/icu/util/ULocale;", {rt.new_string_utf8(locale)}));
  rt::GlobalRef keep(rt, loc);
  Handle col = Handle(rt.call_static("Landroid/icu/text/Collator;", "getInstance",
                                     "(Landroid/icu/util/ULocale;)Landroid/icu/text/Collator;", {loc}));
  if (primary) rt.call_virtual(col, "setStrength", "(I)V", {0});  // Collator.PRIMARY
  auto* c = new JavaCollator{rt::GlobalRef(rt, col)};
  return sqlite3_create_collation_v2(db, name, SQLITE_UTF8, c, collate, collator_destroy);
}

// _DELETE_FILE (sqlite3_android.cpp): unlink of a file under EXTERNAL_STORAGE
// (/sdcard here), no ".." components; 1 when deleted, 0 otherwise, null for a refused path.
// REGEXP (SQLite's ICU extension, ext/icu/icu.c icuRegexpFunc, built into Android's SQLite: the
// android functions of sqlite3_android.cpp have none): "text REGEXP pattern" calls
// REGEXP(pattern, text); true when the whole text matches (uregex_matches), with ICU's syntax
// (our engine, as java.util.regex); a NULL argument gives NULL; the compiled pattern is kept as
// the statement's auxiliary data. MediaProvider's queries exclude pending files with it.
void regexp(sqlite3_context* context, int argc, sqlite3_value** argv) {
  using Compiled = std::shared_ptr<const regex::Pattern>;
  auto* pattern = static_cast<Compiled*>(sqlite3_get_auxdata(context, 0));
  Compiled local;
  if (!pattern) {
    const unsigned char* source = sqlite3_value_text(argv[0]);
    if (!source) return;
    try {
      local = regex::Pattern::compile(text::utf8_to_utf16(reinterpret_cast<const char*>(source)), 0);
    } catch (const std::exception&) {
      sqlite3_result_error(context, "Error compiling regular expression", -1);
      return;
    }
    sqlite3_set_auxdata(context, 0, new Compiled(local), [](void* p) { delete static_cast<Compiled*>(p); });
    pattern = &local;
  }
  const unsigned char* text = argc > 1 ? sqlite3_value_text(argv[1]) : nullptr;
  if (!text) return;
  std::u16string input = text::utf8_to_utf16(reinterpret_cast<const char*>(text));
  regex::Matcher m(*pattern);
  int32_t length = int32_t(input.size());
  m.set_input(std::move(input), 0, length);
  try {
    sqlite3_result_int(context, m.matches() ? 1 : 0);
  } catch (const std::exception&) {
    sqlite3_result_error(context, "Error matching regular expression", -1);
  }
}

void delete_file(sqlite3_context* context, int argc, sqlite3_value** argv) {
  if (argc != 1) {
    sqlite3_result_int(context, 0);
    return;
  }
  const char* path = reinterpret_cast<const char*>(sqlite3_value_text(argv[0]));
  if (!path || std::strstr(path, "/../")) {
    sqlite3_result_null(context);
    return;
  }
  const char* external = "/sdcard";
  if (std::strncmp(external, path, std::strlen(external)) != 0) {
    sqlite3_result_null(context);
    return;
  }
  try {
    libcore_vfs().unlink(path);
    sqlite3_result_int(context, 1);
  } catch (...) {
    sqlite3_result_int(context, 0);
  }
}

// sqliteCustomScalarFunctionCallback: UnaryOperator<String>.apply on the first argument.
struct JavaFunction {
  rt::GlobalRef function;
};

void custom_scalar(sqlite3_context* context, int, sqlite3_value** argv) {
  Runtime* rt = t_runtime;
  auto* f = static_cast<JavaFunction*>(sqlite3_user_data(context));
  if (!rt) {
    sqlite3_result_error(context, "Exception thrown by custom scalar function", -1);
    return;
  }
  try {
    const char* arg = reinterpret_cast<const char*>(sqlite3_value_text(argv[0]));
    Handle s = arg ? rt->new_string(text::utf8_to_utf16(arg)) : kNull;
    rt::GlobalRef keep(*rt, s);
    Handle res = Handle(rt->call_virtual(f->function.get(), "apply", "(Ljava/lang/Object;)Ljava/lang/Object;", {s}));
    if (res == kNull) {
      sqlite3_result_null(context);
    } else {
      std::string out = text::utf16_to_utf8(rt->string_value(res));
      sqlite3_result_text(context, out.c_str(), -1, SQLITE_TRANSIENT);
    }
  } catch (const rt::JavaThrow&) {
    log::error("SQLiteConnection", "Exception thrown by custom scalar function");
    sqlite3_result_error(context, "Exception thrown by custom scalar function", -1);
  }
}

void function_destroy(void* data) { delete static_cast<JavaFunction*>(data); }

int execute_non_query(Runtime& rt, Connection& c, sqlite3_stmt* s, bool pragma) {
  int rc = sqlite3_step(s);
  if (pragma) {
    while (rc == SQLITE_ROW) rc = sqlite3_step(s);
  }
  if (rc == SQLITE_ROW) {
    throw_sqlite3(rt, "Queries can be performed using SQLiteDatabase query or rawQuery methods only.");
  } else if (rc != SQLITE_DONE) {
    throw_sqlite3(rt, c.db);
  }
  return rc;
}

int execute_one_row_query(Runtime& rt, Connection& c, sqlite3_stmt* s) {
  int rc = sqlite3_step(s);
  if (rc != SQLITE_ROW) throw_sqlite3(rt, c.db);
  return rc;
}

enum CopyRowResult { kCprOk, kCprFull, kCprError };

CopyRowResult copy_row(Window& w, sqlite3_stmt* s, int num_columns, int added_rows, std::string& error) {
  if (w.alloc_row()) return kCprFull;
  CopyRowResult result = kCprOk;
  uint32_t row = uint32_t(added_rows);
  for (int i = 0; i < num_columns; i++) {
    int type = sqlite3_column_type(s, i);
    Status st;
    if (type == SQLITE_TEXT) {
      const char* t = reinterpret_cast<const char*>(sqlite3_column_text(s, i));
      size_t size_including_null = size_t(sqlite3_column_bytes(s, i)) + 1;
      st = w.put_blob_or_string(row, uint32_t(i), t, size_including_null, kFieldString);
    } else if (type == SQLITE_INTEGER) {
      st = w.put_long(row, uint32_t(i), sqlite3_column_int64(s, i));
    } else if (type == SQLITE_FLOAT) {
      st = w.put_double(row, uint32_t(i), sqlite3_column_double(s, i));
    } else if (type == SQLITE_BLOB) {
      st = w.put_blob_or_string(row, uint32_t(i), sqlite3_column_blob(s, i), size_t(sqlite3_column_bytes(s, i)),
                                kFieldBlob);
    } else if (type == SQLITE_NULL) {
      st = w.put_null(row, uint32_t(i));
    } else {
      error = "Unknown column type when filling window";
      result = kCprError;
      break;
    }
    if (st) {
      result = kCprFull;
      break;
    }
  }
  if (result != kCprOk) w.free_last_row();
  return result;
}

// Fills a CharArrayBuffer (fillCharArrayBufferUTF, clearCharArrayBuffer).
void fill_char_buffer(Runtime& rt, Handle buffer, const std::u16string& value) {
  if (buffer == kNull) rt.throw_npe({});
  rt::Object& o = rt.nonnull(buffer, "CharArrayBuffer");
  rt::Field* data_field = find_field(o.klass, "data", "[C");
  rt::Field* size_field = find_field(o.klass, "sizeCopied", "I");
  if (!data_field || !size_field) rt.throw_new("Ljava/lang/InternalError;", "CharArrayBuffer incomplet");
  Handle arr = Handle(o.fields.at(data_field->slot));
  if (arr == kNull || (!value.empty() && rt.array(arr, "char[]").length < value.size())) {
    int32_t capacity = std::max<int32_t>(int32_t(value.size()), 64);
    arr = rt.new_array("[C", capacity);
    rt.nonnull(buffer, "CharArrayBuffer").fields.at(data_field->slot) = arr;
  }
  if (!value.empty()) std::memcpy(rt.array(arr, "char[]").data.data(), value.data(), value.size() * 2);
  rt.nonnull(buffer, "CharArrayBuffer").fields.at(size_field->slot) = uint32_t(value.size());
}

}  // namespace

void sqlite_sleep(int micros) {
  auto sleep = [micros] {
    if (!clock::precise_sleep(int64_t(micros) * 1000)) {
      int64_t end = clock::monotonic_nanos() + int64_t(micros) * 1000;
      while (clock::monotonic_nanos() < end) {
      }
    }
  };
  if (t_runtime) {
    t_runtime->run_blocking(sleep);
  } else {
    sleep();
  }
}

// --- SQLiteRawStatement (android_database_SQLiteRawStatement.cpp, API 35) --------
// The statement is a PreparedStatement of the session (nativePrepareStatement's handle); its
// errors are those of its database (sqlite3_db_handle). step returns SQLITE_ROW, SQLITE_DONE,
// and SQLITE_BUSY or SQLITE_LOCKED, which the Java side turns into SQLiteDatabaseLockedException;
// any other result throws when asked to. A column outside the current row is SQLITE_RANGE
// ("column index N out of bounds [0,M]").
static void register_raw_statement(rt::NativeRegistry& r) {
  const char* rs = "Landroid/database/sqlite/SQLiteRawStatement;";
  auto check = [](Runtime& rt, sqlite3_stmt* s, int err) {
    if (err != SQLITE_OK) throw_sqlite3(rt, sqlite3_db_handle(s));
  };
  // throwIfInvalidColumn.
  auto column = [](Runtime& rt, NativeArgs& a) -> sqlite3_stmt* {
    sqlite3_stmt* s = statement(rt, a.i64(0));
    int col = a.i32(2), count = sqlite3_data_count(s);
    if (col < 0 || col >= count) {
      std::string message = "column index " + std::to_string(col) + " out of bounds [0," + std::to_string(count - 1) + "]";
      throw_sqlite3(rt, SQLITE_RANGE, sqlite3_errstr(SQLITE_RANGE), message.c_str());
    }
    return s;
  };
  // throwIfError: after a null value, the database's error if there is one.
  auto if_error = [](Runtime& rt, sqlite3_stmt* s) {
    switch (sqlite3_errcode(sqlite3_db_handle(s))) {
      case SQLITE_OK:
      case SQLITE_ROW:
      case SQLITE_DONE: return;
      default: throw_sqlite3(rt, sqlite3_db_handle(s));
    }
  };
  r.bind(rs, "nativeStep", "(JZ)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    SqliteScope scope(rt);
    sqlite3_stmt* s = statement(rt, a.i64(0));
    int err = sqlite3_step(s);
    switch (err) {
      case SQLITE_ROW:
      case SQLITE_DONE:
      case SQLITE_BUSY:
      case SQLITE_LOCKED: return rt::ret_int(err);
      default:
        if (a.i32(2) != 0) throw_sqlite3(rt, sqlite3_db_handle(s));
        return rt::ret_int(err);
    }
  });
  r.bind(rs, "nativeReset", "(JZ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    SqliteScope scope(rt);
    sqlite3_stmt* s = statement(rt, a.i64(0));
    sqlite3_reset(s);
    if (a.i32(2) != 0) sqlite3_clear_bindings(s);
    return 0;
  });
  r.bind(rs, "nativeClearBindings", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    sqlite3_clear_bindings(statement(rt, a.i64(0)));
    return 0;
  });
  r.bind(rs, "nativeBindParameterCount", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(sqlite3_bind_parameter_count(statement(rt, a.i64(0))));
  });
  r.bind(rs, "nativeBindParameterIndex", "(JLjava/lang/String;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::string name = text::utf16_to_utf8(java_string(rt, a.h(2)));
    return rt::ret_int(sqlite3_bind_parameter_index(statement(rt, a.i64(0)), name.c_str()));
  });
  r.bind(rs, "nativeBindParameterName", "(JI)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const char* name = sqlite3_bind_parameter_name(statement(rt, a.i64(0)), a.i32(2));
    return rt::ret_obj(name ? rt.new_string_utf8(name) : kNull);
  });
  r.bind(rs, "nativeBindNull", "(JI)V", [check](Runtime& rt, NativeArgs& a) -> uint64_t {
    sqlite3_stmt* s = statement(rt, a.i64(0));
    check(rt, s, sqlite3_bind_null(s, a.i32(2)));
    return 0;
  });
  r.bind(rs, "nativeBindInt", "(JII)V", [check](Runtime& rt, NativeArgs& a) -> uint64_t {
    sqlite3_stmt* s = statement(rt, a.i64(0));
    check(rt, s, sqlite3_bind_int(s, a.i32(2), a.i32(3)));
    return 0;
  });
  r.bind(rs, "nativeBindLong", "(JIJ)V", [check](Runtime& rt, NativeArgs& a) -> uint64_t {
    sqlite3_stmt* s = statement(rt, a.i64(0));
    check(rt, s, sqlite3_bind_int64(s, a.i32(2), a.i64(3)));
    return 0;
  });
  r.bind(rs, "nativeBindDouble", "(JID)V", [check](Runtime& rt, NativeArgs& a) -> uint64_t {
    sqlite3_stmt* s = statement(rt, a.i64(0));
    check(rt, s, sqlite3_bind_double(s, a.i32(2), a.f64(3)));
    return 0;
  });
  r.bind(rs, "nativeBindText", "(JILjava/lang/String;)V", [check](Runtime& rt, NativeArgs& a) -> uint64_t {
    sqlite3_stmt* s = statement(rt, a.i64(0));
    std::u16string v = java_string(rt, a.h(3));
    check(rt, s, sqlite3_bind_text16(s, a.i32(2), v.data(), int(v.size() * 2), SQLITE_TRANSIENT));
    return 0;
  });
  r.bind(rs, "nativeBindBlob", "(JI[BII)V", [check](Runtime& rt, NativeArgs& a) -> uint64_t {
    sqlite3_stmt* s = statement(rt, a.i64(0));
    if (a.h(3) == kNull) rt.throw_npe({});
    const auto& bytes = rt.array(a.h(3), "byte[]").data;
    int32_t offset = a.i32(4), length = a.i32(5);
    if (offset < 0 || length < 0 || size_t(offset) + size_t(length) > bytes.size()) {
      rt.throw_new("Ljava/lang/ArrayIndexOutOfBoundsException;", "");
    }
    std::vector<uint8_t> v(bytes.begin() + offset, bytes.begin() + offset + length);
    check(rt, s, sqlite3_bind_blob(s, a.i32(2), blob_pointer(v), length, SQLITE_TRANSIENT));
    return 0;
  });
  r.bind(rs, "nativeColumnCount", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(sqlite3_column_count(statement(rt, a.i64(0))));
  });
  r.bind(rs, "nativeColumnName", "(JI)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto* name = static_cast<const char16_t*>(sqlite3_column_name16(statement(rt, a.i64(0)), a.i32(2)));
    return rt::ret_obj(name ? rt.new_string(std::u16string(name)) : kNull);
  });
  r.bind(rs, "nativeColumnType", "(JI)I", [column](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(sqlite3_column_type(column(rt, a), a.i32(2)));
  });
  r.bind(rs, "nativeColumnBytes", "(JI)I", [column](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(sqlite3_column_bytes(column(rt, a), a.i32(2)));
  });
  r.bind(rs, "nativeColumnInt", "(JI)I", [column](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(sqlite3_column_int(column(rt, a), a.i32(2)));
  });
  r.bind(rs, "nativeColumnLong", "(JI)J", [column](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_long(sqlite3_column_int64(column(rt, a), a.i32(2)));
  });
  r.bind(rs, "nativeColumnDouble", "(JI)D", [column](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_double(sqlite3_column_double(column(rt, a), a.i32(2)));
  });
  r.bind(rs, "nativeColumnText", "(JI)Ljava/lang/String;", [column, if_error](Runtime& rt, NativeArgs& a) -> uint64_t {
    sqlite3_stmt* s = column(rt, a);
    auto* t = static_cast<const char16_t*>(sqlite3_column_text16(s, a.i32(2)));
    if (!t) {
      if_error(rt, s);
      return rt::ret_obj(kNull);
    }
    size_t length = size_t(sqlite3_column_bytes16(s, a.i32(2))) / 2;
    return rt::ret_obj(rt.new_string(std::u16string(t, length)));
  });
  r.bind(rs, "nativeColumnBlob", "(JI)[B", [column, if_error](Runtime& rt, NativeArgs& a) -> uint64_t {
    sqlite3_stmt* s = column(rt, a);
    const void* data = sqlite3_column_blob(s, a.i32(2));
    if (!data) {
      if_error(rt, s);
      // A zero-length blob has no pointer either: an empty array, null for NULL only.
      return rt::ret_obj(sqlite3_column_type(s, a.i32(2)) == SQLITE_NULL ? kNull : rt.new_array("[B", 0));
    }
    int size = sqlite3_column_bytes(s, a.i32(2));
    Handle arr = rt.new_array("[B", size);
    if (size > 0) std::memcpy(rt.array(arr, "byte[]").data.data(), data, size_t(size));
    return rt::ret_obj(arr);
  });
  // columnBuffer: up to length bytes of the value, from srcOffset, into buffer at offset.
  r.bind(rs, "nativeColumnBuffer", "(JI[BIII)I", [column, if_error](Runtime& rt, NativeArgs& a) -> uint64_t {
    sqlite3_stmt* s = column(rt, a);
    if (a.h(3) == kNull) rt.throw_npe({});
    int32_t offset = a.i32(4), length = a.i32(5), src = a.i32(6);
    const void* data = sqlite3_column_blob(s, a.i32(2));
    if (!data) {
      if_error(rt, s);
      return rt::ret_int(0);
    }
    int size = sqlite3_column_bytes(s, a.i32(2));
    if (size == 0 || src < 0 || size <= src) return rt::ret_int(0);
    int32_t want = std::min(size - src, length);
    auto& buffer = rt.array(a.h(3), "byte[]").data;
    if (offset < 0 || want < 0 || size_t(offset) + size_t(want) > buffer.size()) {
      rt.throw_new("Ljava/lang/ArrayIndexOutOfBoundsException;", "");
    }
    std::memcpy(buffer.data() + offset, static_cast<const uint8_t*>(data) + src, size_t(want));
    return rt::ret_int(want);
  });
}

void register_framework_sqlite(rt::NativeRegistry& r) {
  sqlite_vfs_link();
  // sqliteInitialize, when the JNI methods of SQLiteGlobal are registered.
  sqlite3_config(SQLITE_CONFIG_MULTITHREAD);
  sqlite3_config(SQLITE_CONFIG_LOG, &log_callback, nullptr);
  sqlite3_soft_heap_limit(8 * 1024 * 1024);
  sqlite3_initialize();

  r.bind("Landroid/database/sqlite/SQLiteGlobal;", "nativeReleaseMemory", "()I", [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_int(sqlite3_release_memory(8 * 1024 * 1024));
  });

  // --- CursorWindow ---
  const char* cw = "Landroid/database/CursorWindow;";
  r.bind(cw, "nativeCreate", "(Ljava/lang/String;I)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::string name = a.h(0) == kNull ? "" : text::utf16_to_utf8(rt.string_value(a.h(0)));
    int32_t size = a.i32(1);
    if (size < 0) {
      rt.throw_new("Landroid/database/CursorWindowAllocationException;",
                   "Could not allocate CursorWindow '" + name + "' of size " + std::to_string(size) +
                       " due to error " + std::to_string(-38) + ".");  // INVALID_OPERATION
    }
    auto w = std::make_shared<Window>();
    w->name = name;
    w->size = std::min<uint32_t>(kInlineSize, uint32_t(size));
    w->inflated_size = uint32_t(size);
    w->data.assign(w->size, 0);
    w->clear();
    return rt::ret_long(windows().add(w));
  });
  // CursorWindow::writeToParcel.
  r.bind(cw, "nativeWriteToParcel", "(JLandroid/os/Parcel;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto w = window(rt, a.i64(0));
    Handle parcel = a.h(2);
    std::vector<uint8_t> compact;
    std::string name;
    uint32_t rows, columns;
    {
      std::lock_guard<std::mutex> guard(w->lock);
      name = w->name;
      rows = w->num_rows;
      columns = w->num_columns;
      if (rows != 0) {
        uint32_t slots = w->size_of_slots();
        compact.assign(size_t(w->alloc_offset) + slots, 0);
        std::memcpy(compact.data(), w->data.data(), w->alloc_offset);
        std::memcpy(compact.data() + compact.size() - slots, w->data.data() + w->slots_offset, slots);
      }
    }
    parcel_write_string8(rt, parcel, name);
    parcel_write_i32(rt, parcel, int32_t(rows));
    parcel_write_i32(rt, parcel, int32_t(columns));
    parcel_write_i32(rt, parcel, int32_t(compact.size()));
    parcel_write_i32(rt, parcel, 0);  // isAshmem: false
    if (!compact.empty()) parcel_write_raw(rt, parcel, compact.data(), uint32_t(compact.size()));
    return 0;
  });
  // CursorWindow::createFromParcel: read-only, its size as sent.
  r.bind(cw, "nativeCreateFromParcel", "(Landroid/os/Parcel;)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    Handle parcel = a.h(0);
    bool ok = true;
    auto w = std::make_shared<Window>();
    w->name = parcel_read_string8(rt, parcel, &ok);
    w->num_rows = uint32_t(parcel_read_i32(rt, parcel, &ok));
    w->num_columns = uint32_t(parcel_read_i32(rt, parcel, &ok));
    w->size = uint32_t(parcel_read_i32(rt, parcel, &ok));
    bool is_ashmem = parcel_read_i32(rt, parcel, &ok) != 0;
    if (ok && !is_ashmem && uint64_t(w->num_rows) * w->num_columns * kSlotSizeBytes <= w->size) {
      w->data.assign(w->size, 0);
      if (w->size > 0) ok = parcel_read_raw(rt, parcel, w->data.data(), w->size);
    } else {
      ok = false;
    }
    if (!ok) {
      rt.throw_new("Landroid/database/CursorWindowAllocationException;",
                   "Could not create CursorWindow from Parcel due to error " + std::to_string(-2147483647 - 1) +
                       ", process fd count=0");  // UNKNOWN_ERROR
    }
    w->inflated_size = w->size;
    w->slots_offset = w->size - w->num_rows * w->num_columns * kSlotSizeBytes;
    w->alloc_offset = w->slots_offset;
    w->read_only = true;
    return rt::ret_long(windows().add(w));
  });
  r.bind(cw, "nativeDispose", "(J)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    windows().remove(a.i64(0));
    return 0;
  });
  r.bind(cw, "nativeGetName", "(J)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto w = window(rt, a.i64(0));
    return rt::ret_obj(rt.new_string_utf8(w->name));
  });
  r.bind(cw, "nativeClear", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto w = window(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(w->lock);
    if (!w->read_only) w->clear();  // CursorWindow::clear: INVALID_OPERATION, ignored
    return 0;
  });
  r.bind(cw, "nativeGetNumRows", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto w = window(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(w->lock);
    return rt::ret_int(int32_t(w->num_rows));
  });
  r.bind(cw, "nativeSetNumColumns", "(JI)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto w = window(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(w->lock);
    return rt::ret_bool(w->set_num_columns(uint32_t(a.i32(2))) == kOk);
  });
  r.bind(cw, "nativeAllocRow", "(J)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto w = window(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(w->lock);
    return rt::ret_bool(w->alloc_row() == kOk);
  });
  r.bind(cw, "nativeFreeLastRow", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto w = window(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(w->lock);
    w->free_last_row();
    return 0;
  });
  r.bind(cw, "nativeGetType", "(JII)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto w = window(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(w->lock);
    FieldSlot* s = w->field_slot(uint32_t(a.i32(2)), uint32_t(a.i32(3)));
    return rt::ret_int(s ? s->type : kFieldNull);
  });
  r.bind(cw, "nativeGetBlob", "(JII)[B", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto w = window(rt, a.i64(0));
    int32_t row = a.i32(2), column = a.i32(3);
    std::vector<uint8_t> bytes;
    int32_t type;
    {
      std::lock_guard<std::mutex> guard(w->lock);
      FieldSlot* s = w->field_slot(uint32_t(row), uint32_t(column));
      if (!s) throw_row_col(rt, row, column);
      type = s->type;
      if (type == kFieldBlob || type == kFieldString) {
        const uint8_t* p = w->buffer_of(s);
        if (!p) throw_sqlite3(rt, "Native could not read blob slot");
        bytes.assign(p, p + s->data.buffer.size);
      }
    }
    if (type == kFieldBlob || type == kFieldString) {
      Handle arr = rt.new_array("[B", int32_t(bytes.size()));
      if (!bytes.empty()) std::memcpy(rt.array(arr, "byte[]").data.data(), bytes.data(), bytes.size());
      return rt::ret_obj(arr);
    }
    if (type == kFieldInteger) throw_sqlite3(rt, "INTEGER data in nativeGetBlob ");
    if (type == kFieldFloat) throw_sqlite3(rt, "FLOAT data in nativeGetBlob ");
    if (type == kFieldNull) return rt::ret_obj(kNull);
    throw_unknown_type(rt, type);
  });
  // The text of a field: UTF-8 in the window, as getString/copyStringToBuffer read it.
  struct Text {
    int32_t type = kFieldNull;
    std::u16string value;
    bool null = false;
  };
  auto read_text = [](Runtime& rt, NativeArgs& a) -> Text {
    auto w = window(rt, a.i64(0));
    int32_t row = a.i32(2), column = a.i32(3);
    Text t;
    std::lock_guard<std::mutex> guard(w->lock);
    FieldSlot* s = w->field_slot(uint32_t(row), uint32_t(column));
    if (!s) throw_row_col(rt, row, column);
    t.type = s->type;
    if (t.type == kFieldString) {
      const uint8_t* p = w->buffer_of(s);
      if (!p) throw_sqlite3(rt, "Native could not read string slot");
      size_t with_null = s->data.buffer.size;
      if (with_null > 1) t.value = text::utf8_to_utf16(std::string_view(reinterpret_cast<const char*>(p), with_null - 1));
    } else if (t.type == kFieldInteger) {
      t.value = text::utf8_to_utf16(format_long(s->data.l));
    } else if (t.type == kFieldFloat) {
      t.value = text::utf8_to_utf16(format_double(s->data.d));
    } else if (t.type == kFieldNull) {
      t.null = true;
    } else if (t.type == kFieldBlob) {
      throw_sqlite3(rt, "Unable to convert BLOB to string");
    } else {
      throw_unknown_type(rt, t.type);
    }
    return t;
  };
  r.bind(cw, "nativeGetString", "(JII)Ljava/lang/String;", [read_text](Runtime& rt, NativeArgs& a) -> uint64_t {
    Text t = read_text(rt, a);
    if (t.null) return rt::ret_obj(kNull);
    return rt::ret_obj(rt.new_string(t.value));
  });
  r.bind(cw, "nativeCopyStringToBuffer", "(JIILandroid/database/CharArrayBuffer;)V",
         [read_text](Runtime& rt, NativeArgs& a) -> uint64_t {
           Text t = read_text(rt, a);
           fill_char_buffer(rt, a.h(4), t.value);
           return 0;
         });
  r.bind(cw, "nativeGetLong", "(JII)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto w = window(rt, a.i64(0));
    int32_t row = a.i32(2), column = a.i32(3);
    std::lock_guard<std::mutex> guard(w->lock);
    FieldSlot* s = w->field_slot(uint32_t(row), uint32_t(column));
    if (!s) throw_row_col(rt, row, column);
    switch (s->type) {
      case kFieldInteger: return rt::ret_long(s->data.l);
      case kFieldString: {
        const uint8_t* p = w->buffer_of(s);
        std::string v = (p && s->data.buffer.size > 1) ? std::string(reinterpret_cast<const char*>(p)) : "";
        return rt::ret_long(v.empty() ? 0 : std::strtoll(v.c_str(), nullptr, 0));
      }
      case kFieldFloat: return rt::ret_long(int64_t(s->data.d));
      case kFieldNull: return rt::ret_long(0);
      case kFieldBlob: throw_sqlite3(rt, "Unable to convert BLOB to long");
      default: throw_unknown_type(rt, s->type);
    }
  });
  r.bind(cw, "nativeGetDouble", "(JII)D", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto w = window(rt, a.i64(0));
    int32_t row = a.i32(2), column = a.i32(3);
    std::lock_guard<std::mutex> guard(w->lock);
    FieldSlot* s = w->field_slot(uint32_t(row), uint32_t(column));
    if (!s) throw_row_col(rt, row, column);
    switch (s->type) {
      case kFieldFloat: return rt::ret_double(s->data.d);
      case kFieldString: {
        const uint8_t* p = w->buffer_of(s);
        std::string v = (p && s->data.buffer.size > 1) ? std::string(reinterpret_cast<const char*>(p)) : "";
        return rt::ret_double(v.empty() ? 0.0 : std::strtod(v.c_str(), nullptr));
      }
      case kFieldInteger: return rt::ret_double(double(s->data.l));
      case kFieldNull: return rt::ret_double(0.0);
      case kFieldBlob: throw_sqlite3(rt, "Unable to convert BLOB to double");
      default: throw_unknown_type(rt, s->type);
    }
  });
  r.bind(cw, "nativePutBlob", "(J[BII)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto w = window(rt, a.i64(0));
    if (a.h(2) == kNull) rt.throw_npe({});
    std::vector<uint8_t> bytes = rt.array(a.h(2), "byte[]").data;
    std::lock_guard<std::mutex> guard(w->lock);
    return rt::ret_bool(w->put_blob_or_string(uint32_t(a.i32(3)), uint32_t(a.i32(4)), bytes.data(), bytes.size(),
                                              kFieldBlob) == kOk);
  });
  r.bind(cw, "nativePutString", "(JLjava/lang/String;II)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto w = window(rt, a.i64(0));
    std::string value = text::utf16_to_utf8(java_string(rt, a.h(2)));
    std::lock_guard<std::mutex> guard(w->lock);
    return rt::ret_bool(w->put_blob_or_string(uint32_t(a.i32(3)), uint32_t(a.i32(4)), value.c_str(), value.size() + 1,
                                              kFieldString) == kOk);
  });
  r.bind(cw, "nativePutLong", "(JJII)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto w = window(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(w->lock);
    return rt::ret_bool(w->put_long(uint32_t(a.i32(4)), uint32_t(a.i32(5)), a.i64(2)) == kOk);
  });
  r.bind(cw, "nativePutDouble", "(JDII)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto w = window(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(w->lock);
    return rt::ret_bool(w->put_double(uint32_t(a.i32(4)), uint32_t(a.i32(5)), a.f64(2)) == kOk);
  });
  r.bind(cw, "nativePutNull", "(JII)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto w = window(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(w->lock);
    return rt::ret_bool(w->put_null(uint32_t(a.i32(2)), uint32_t(a.i32(3))) == kOk);
  });

  // --- SQLiteConnection ---
  const char* sc = "Landroid/database/sqlite/SQLiteConnection;";
  r.bind(sc, "nativeOpen", "(Ljava/lang/String;ILjava/lang/String;ZZII)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    SqliteScope scope(rt);
    std::string path = text::utf16_to_utf8(java_string(rt, a.h(0)));
    int32_t open_flags = a.i32(1);
    std::string label = text::utf16_to_utf8(java_string(rt, a.h(2)));
    int32_t lookaside_size = a.i32(5), lookaside_count = a.i32(6);
    int flags;
    if (open_flags & kCreateIfNecessary) {
      flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE;
    } else if (open_flags & kOpenReadOnly) {
      flags = SQLITE_OPEN_READONLY;
    } else {
      flags = SQLITE_OPEN_READWRITE;
    }
    sqlite3* db = nullptr;
    int err = sqlite3_open_v2(path.c_str(), &db, flags, nullptr);
    if (err != SQLITE_OK) {
      int code = sqlite3_extended_errcode(db);
      std::string msg = sqlite3_errmsg(db);
      sqlite3_close(db);
      throw_sqlite3(rt, code, msg.c_str(), "could not open database");
    }
    auto fail = [&](const char* what) {
      int code = sqlite3_extended_errcode(db);
      std::string msg = sqlite3_errmsg(db);
      sqlite3_close(db);
      throw_sqlite3(rt, code, msg.c_str(), what);
    };
    if (lookaside_size >= 0 && lookaside_count >= 0) {
      if (sqlite3_db_config(db, SQLITE_DBCONFIG_LOOKASIDE, nullptr, lookaside_size, lookaside_count) != SQLITE_OK) {
        fail("Cannot set lookaside");
      }
    }
    if (open_flags & kNoDoubleQuotedStrs) {
      sqlite3_db_config(db, SQLITE_DBCONFIG_DQS_DDL, 0, nullptr);
      sqlite3_db_config(db, SQLITE_DBCONFIG_DQS_DML, 0, nullptr);
    }
    if ((flags & SQLITE_OPEN_READWRITE) && sqlite3_db_readonly(db, nullptr)) {
      fail("Could not open the database in read/write mode.");
    }
    if (sqlite3_busy_timeout(db, kBusyTimeoutMs) != SQLITE_OK) fail("Could not set busy timeout");
    // register_android_functions (UTF16_STORAGE 0): _DELETE_FILE; the UNICODE collation.
    if (sqlite3_create_function(db, "_DELETE_FILE", 1, SQLITE_UTF8, nullptr, delete_file, nullptr, nullptr) !=
            SQLITE_OK ||
        // SQLite's ICU extension (ext/icu/icu.c), built into Android's: REGEXP.
        sqlite3_create_function(db, "regexp", 2, SQLITE_UTF8 | SQLITE_DETERMINISTIC | SQLITE_INNOCUOUS, nullptr, regexp,
                                nullptr, nullptr) != SQLITE_OK ||
        register_collator(rt, db, "UNICODE", "") != SQLITE_OK) {
      fail("Could not register Android SQL functions.");
    }
    auto c = std::make_shared<Connection>();
    c->db = db;
    c->open_flags = open_flags;
    c->path = path;
    c->label = label;
    return rt::ret_long(connections().add(c));
  });
  r.bind(sc, "nativeClose", "(JZ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    SqliteScope scope(rt);
    auto c = connections().get(a.i64(0));
    if (!c) return 0;
    if (c->table_query) {
      sqlite3_finalize(c->table_query);
      c->table_query = nullptr;
    }
    if (a.i32(2)) {
      int unused = 0;
      sqlite3_db_config(c->db, SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, 1, &unused);
    }
    if (sqlite3_close(c->db) != SQLITE_OK) throw_sqlite3(rt, c->db, "Count not close db.");
    connections().remove(a.i64(0));
    return 0;
  });
  r.bind(sc, "nativeRegisterCustomScalarFunction", "(JLjava/lang/String;Ljava/util/function/UnaryOperator;)V",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           auto c = connection(rt, a.i64(0));
           std::string name = text::utf16_to_utf8(java_string(rt, a.h(2)));
           auto* f = new JavaFunction{rt::GlobalRef(rt, a.h(3))};
           if (sqlite3_create_function_v2(c->db, name.c_str(), 1, SQLITE_UTF8 | SQLITE_DETERMINISTIC, f, custom_scalar,
                                          nullptr, nullptr, function_destroy) != SQLITE_OK) {
             throw_sqlite3(rt, c->db);
           }
           return 0;
         });
  r.bind(sc, "nativeRegisterLocalizedCollators", "(JLjava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    SqliteScope scope(rt);
    auto c = connection(rt, a.i64(0));
    std::string locale = text::utf16_to_utf8(java_string(rt, a.h(2)));
    // register_localized_collators: LOCALIZED and PHONEBOOK, the locale's collator at primary
    // strength (_TOKENIZE is compiled out of Android's sqlite3_android.cpp).
    if (register_collator(rt, c->db, "LOCALIZED", locale, true) != SQLITE_OK) throw_sqlite3(rt, c->db);
    if (register_collator(rt, c->db, "PHONEBOOK", locale, true) != SQLITE_OK) throw_sqlite3(rt, c->db);
    return 0;
  });
  r.bind(sc, "nativePrepareStatement", "(JLjava/lang/String;)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    SqliteScope scope(rt);
    auto c = connection(rt, a.i64(0));
    std::u16string sql = java_string(rt, a.h(2));
    sqlite3_stmt* s = nullptr;
    int err = sqlite3_prepare16_v2(c->db, sql.data(), int(sql.size() * 2), &s, nullptr);
    if (err != SQLITE_OK) {
      std::string message = ", while compiling: " + text::utf16_to_utf8(sql);
      throw_sqlite3(rt, c->db, message.c_str());
    }
    auto st = std::make_shared<Statement>();
    st->stmt = s;
    return rt::ret_long(statements().add(st));
  });
  r.bind(sc, "nativeFinalizeStatement", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    SqliteScope scope(rt);
    auto s = statements().get(a.i64(0));
    if (s) {
      sqlite3_finalize(s->stmt);
      statements().remove(a.i64(0));
    }
    return 0;
  });
  r.bind(sc, "nativeGetParameterCount", "(JJ)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(sqlite3_bind_parameter_count(statement(rt, a.i64(2))));
  });
  r.bind(sc, "nativeIsReadOnly", "(JJ)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_bool(sqlite3_stmt_readonly(statement(rt, a.i64(2))) != 0);
  });
  r.bind(sc, "nativeUpdatesTempOnly", "(JJ)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    SqliteScope scope(rt);
    auto c = connection(rt, a.i64(0));
    sqlite3_stmt* s = statement(rt, a.i64(2));
    if (!c->table_query) {
      const char* sql = "SELECT NULL FROM tables_used(?) WHERE schema != 'temp' AND wr != 0";
      if (sqlite3_prepare_v2(c->db, sql, -1, &c->table_query, nullptr) != SQLITE_OK) {
        log::error("SQLiteConnection", "failed to compile query table");
        return rt::ret_bool(false);
      }
    }
    sqlite3_bind_text(c->table_query, 1, sqlite3_sql(s), -1, SQLITE_STATIC);
    int result = sqlite3_step(c->table_query);
    sqlite3_reset(c->table_query);
    sqlite3_clear_bindings(c->table_query);
    return rt::ret_bool(result == SQLITE_DONE);
  });
  r.bind(sc, "nativeGetColumnCount", "(JJ)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(sqlite3_column_count(statement(rt, a.i64(2))));
  });
  r.bind(sc, "nativeGetColumnName", "(JJI)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto* name = static_cast<const char16_t*>(sqlite3_column_name16(statement(rt, a.i64(2)), a.i32(4)));
    if (!name) return rt::ret_obj(kNull);
    return rt::ret_obj(rt.new_string(std::u16string(name)));
  });
  auto check_bind = [](Runtime& rt, int64_t connection_handle, int err) {
    if (err != SQLITE_OK) throw_sqlite3(rt, connection(rt, connection_handle)->db);
  };
  r.bind(sc, "nativeBindNull", "(JJI)V", [check_bind](Runtime& rt, NativeArgs& a) -> uint64_t {
    check_bind(rt, a.i64(0), sqlite3_bind_null(statement(rt, a.i64(2)), a.i32(4)));
    return 0;
  });
  r.bind(sc, "nativeBindLong", "(JJIJ)V", [check_bind](Runtime& rt, NativeArgs& a) -> uint64_t {
    check_bind(rt, a.i64(0), sqlite3_bind_int64(statement(rt, a.i64(2)), a.i32(4), a.i64(5)));
    return 0;
  });
  r.bind(sc, "nativeBindDouble", "(JJID)V", [check_bind](Runtime& rt, NativeArgs& a) -> uint64_t {
    check_bind(rt, a.i64(0), sqlite3_bind_double(statement(rt, a.i64(2)), a.i32(4), a.f64(5)));
    return 0;
  });
  r.bind(sc, "nativeBindString", "(JJILjava/lang/String;)V", [check_bind](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::u16string v = java_string(rt, a.h(5));
    check_bind(rt, a.i64(0),
               sqlite3_bind_text16(statement(rt, a.i64(2)), a.i32(4), v.data(), int(v.size() * 2), SQLITE_TRANSIENT));
    return 0;
  });
  r.bind(sc, "nativeBindBlob", "(JJI[B)V", [check_bind](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(5) == kNull) rt.throw_npe({});
    std::vector<uint8_t> v = rt.array(a.h(5), "byte[]").data;
    check_bind(rt, a.i64(0),
               sqlite3_bind_blob(statement(rt, a.i64(2)), a.i32(4), blob_pointer(v), int(v.size()), SQLITE_TRANSIENT));
    return 0;
  });
  r.bind(sc, "nativeResetStatementAndClearBindings", "(JJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    SqliteScope scope(rt);
    sqlite3_stmt* s = statement(rt, a.i64(2));
    int err = sqlite3_reset(s);
    if (err == SQLITE_OK) err = sqlite3_clear_bindings(s);
    if (err != SQLITE_OK) throw_sqlite3(rt, connection(rt, a.i64(0))->db);
    return 0;
  });
  r.bind(sc, "nativeExecute", "(JJZ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    SqliteScope scope(rt);
    auto c = connection(rt, a.i64(0));
    execute_non_query(rt, *c, statement(rt, a.i64(2)), a.i32(4) != 0);
    return 0;
  });
  r.bind(sc, "nativeExecuteForChangedRowCount", "(JJ)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    SqliteScope scope(rt);
    auto c = connection(rt, a.i64(0));
    int err = execute_non_query(rt, *c, statement(rt, a.i64(2)), false);
    return rt::ret_int(err == SQLITE_DONE ? sqlite3_changes(c->db) : -1);
  });
  r.bind(sc, "nativeExecuteForLastInsertedRowId", "(JJ)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    SqliteScope scope(rt);
    auto c = connection(rt, a.i64(0));
    int err = execute_non_query(rt, *c, statement(rt, a.i64(2)), false);
    return rt::ret_long(err == SQLITE_DONE && sqlite3_changes(c->db) > 0 ? sqlite3_last_insert_rowid(c->db) : -1);
  });
  r.bind(sc, "nativeExecuteForLong", "(JJ)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    SqliteScope scope(rt);
    auto c = connection(rt, a.i64(0));
    sqlite3_stmt* s = statement(rt, a.i64(2));
    int err = execute_one_row_query(rt, *c, s);
    if (err == SQLITE_ROW && sqlite3_column_count(s) >= 1) return rt::ret_long(sqlite3_column_int64(s, 0));
    return rt::ret_long(-1);
  });
  r.bind(sc, "nativeExecuteForString", "(JJ)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    SqliteScope scope(rt);
    auto c = connection(rt, a.i64(0));
    sqlite3_stmt* s = statement(rt, a.i64(2));
    int err = execute_one_row_query(rt, *c, s);
    if (err == SQLITE_ROW && sqlite3_column_count(s) >= 1) {
      auto* t = static_cast<const char16_t*>(sqlite3_column_text16(s, 0));
      if (t) {
        size_t length = size_t(sqlite3_column_bytes16(s, 0)) / 2;
        return rt::ret_obj(rt.new_string(std::u16string(t, length)));
      }
    }
    return rt::ret_obj(kNull);
  });
  r.bind(sc, "nativeExecuteForCursorWindow", "(JJJIIZ)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    SqliteScope scope(rt);
    auto c = connection(rt, a.i64(0));
    sqlite3_stmt* s = statement(rt, a.i64(2));
    auto w = window(rt, a.i64(4));
    int start_pos = a.i32(6), required_pos = a.i32(7);
    bool count_all_rows = a.i32(8) != 0;
    std::unique_lock<std::mutex> guard(w->lock);
    w->clear();
    int num_columns = sqlite3_column_count(s);
    if (w->set_num_columns(uint32_t(num_columns))) {
      guard.unlock();
      std::string msg = "Failed to set the cursor window column count to " + std::to_string(num_columns) +
                        ", status=" + std::to_string(-38);
      throw_sqlite3(rt, c->db, msg.c_str());
    }
    int retry_count = 0, total_rows = 0, added_rows = 0;
    bool window_full = false;
    std::string error;
    int error_kind = 0;  // 1: copy error, 2: SQLite error, 3: busy retries exceeded
    while (error_kind == 0 && (!window_full || count_all_rows)) {
      int err = sqlite3_step(s);
      if (err == SQLITE_ROW) {
        retry_count = 0;
        total_rows += 1;
        if (start_pos >= total_rows || window_full) continue;
        CopyRowResult cpr = copy_row(*w, s, num_columns, added_rows, error);
        if (cpr == kCprFull && added_rows && start_pos + added_rows <= required_pos) {
          // The window is full before reaching the required row: start a new one at this row.
          w->clear();
          w->set_num_columns(uint32_t(num_columns));
          start_pos += added_rows;
          added_rows = 0;
          cpr = copy_row(*w, s, num_columns, added_rows, error);
        }
        if (cpr == kCprOk) {
          added_rows += 1;
        } else if (cpr == kCprFull) {
          window_full = true;
        } else {
          error_kind = 1;
        }
      } else if (err == SQLITE_DONE) {
        break;
      } else if (err == SQLITE_LOCKED || err == SQLITE_BUSY) {
        if (retry_count > 50) {
          error_kind = 3;
        } else {
          sqlite_sleep(1000);
          retry_count++;
        }
      } else {
        error_kind = 2;
      }
    }
    guard.unlock();
    // Throws after sqlite3_reset, as the JNI does (its exception is pending meanwhile).
    int code = sqlite3_extended_errcode(c->db);
    std::string sqlite_message = sqlite3_errmsg(c->db);
    sqlite3_reset(s);
    if (error_kind == 1) throw_sqlite3(rt, error.c_str());
    if (error_kind == 2) throw_sqlite3(rt, code, sqlite_message.c_str(), nullptr);
    if (error_kind == 3) throw_sqlite3(rt, code, sqlite_message.c_str(), "retrycount exceeded");
    if (start_pos > total_rows) {
      log::error("SQLiteConnection", "startPos " + std::to_string(start_pos) + " > actual rows " + std::to_string(total_rows));
    }
    if (total_rows > 0 && added_rows == 0) {
      std::string msg = "Row too big to fit into CursorWindow requiredPos=" + std::to_string(required_pos) +
                        ", totalRows=" + std::to_string(total_rows);
      throw_sqlite3(rt, SQLITE_TOOBIG, nullptr, msg.c_str());
    }
    return rt::ret_long(int64_t(uint64_t(uint32_t(start_pos)) << 32 | uint32_t(total_rows)));
  });
  r.bind(sc, "nativeGetDbLookaside", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int cur = -1, unused = 0;
    sqlite3_db_status(connection(rt, a.i64(0))->db, SQLITE_DBSTATUS_LOOKASIDE_USED, &cur, &unused, 0);
    return rt::ret_int(cur);
  });
  r.bind(sc, "nativeCancel", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    connection(rt, a.i64(0))->canceled = true;
    return 0;
  });
  r.bind(sc, "nativeResetCancel", "(JZ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = connection(rt, a.i64(0));
    c->canceled = false;
    if (a.i32(2)) {
      sqlite3_progress_handler(c->db, 4, progress_callback, c.get());
    } else {
      sqlite3_progress_handler(c->db, 0, nullptr, nullptr);
    }
    return 0;
  });
  r.bind(sc, "nativeLastInsertRowId", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(int32_t(sqlite3_last_insert_rowid(connection(rt, a.i64(0))->db)));
  });
  r.bind(sc, "nativeChanges", "(J)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_long(sqlite3_changes64(connection(rt, a.i64(0))->db));
  });
  r.bind(sc, "nativeTotalChanges", "(J)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_long(sqlite3_total_changes64(connection(rt, a.i64(0))->db));
  });
  register_raw_statement(r);
}

}  // namespace aa::bridge
