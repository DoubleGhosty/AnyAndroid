// The fonts and the small families of libandroid (test_native_families.cpp), called as a library of the NDK calls them,
// on x86_64 and on arm64, in a process without a framework: what each gives when no service is there. Expected results
// are those of the sources of android-17.0.0_r1 (native/android, androidfw/ObbFile.cpp, modules/NpuManager/ndk). Each
// function returns 0, or the line of the first check that failed.
#include <stddef.h>
#include <stdint.h>

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
extern int* __errno(void);
#define errno (*__errno())
extern int strcmp(const char*, const char*), memcmp(const void*, const void*, size_t);
extern void *memset(void*, int, size_t), *memcpy(void*, const void*, size_t);
extern size_t strlen(const char*);
extern int open(const char*, int, ...), close(int), fcntl(int, int, ...), unlink(const char*);
extern int64_t write(int, const void*, size_t);

typedef struct AFont AFont;
extern void *ASystemFontIterator_open(void), ASystemFontIterator_close(void*);
extern AFont* ASystemFontIterator_next(void*);
extern void AFont_close(AFont*);
extern const char *AFont_getFontFilePath(const AFont*), *AFont_getLocale(const AFont*);
extern uint16_t AFont_getWeight(const AFont*);
extern _Bool AFont_isItalic(const AFont*);
extern size_t AFont_getCollectionIndex(const AFont*), AFont_getAxisCount(const AFont*);
extern uint32_t AFont_getAxisTag(const AFont*, uint32_t);
extern float AFont_getAxisValue(const AFont*, uint32_t);
extern void *AFontMatcher_create(void), AFontMatcher_destroy(void*), AFontMatcher_setStyle(void*, uint16_t, _Bool);
extern void AFontMatcher_setLocales(void*, const char*), AFontMatcher_setFamilyVariant(void*, uint32_t);

static int is_font(const AFont* f, const char* path, const char* locale, int weight, int italic, size_t index, size_t axes) {
  const char* l = AFont_getLocale(f);
  return f && !strcmp(AFont_getFontFilePath(f), path) && (locale ? l && !strcmp(l, locale) : !l) && AFont_getWeight(f) == weight &&
         AFont_isItalic(f) == italic && AFont_getCollectionIndex(f) == index && AFont_getAxisCount(f) == axes;
}

// The fonts.xml of test_native_families.cpp.
int fonts_of_the_files(void) {
  void* it = ASystemFontIterator_open();
  CHECK(it);
  AFont* f = ASystemFontIterator_next(it);
  CHECK(is_font(f, "/system/fonts/Var.ttf", 0, 100, 0, 0, 2));
  CHECK(AFont_getAxisTag(f, 0) == 0x77647468 && AFont_getAxisValue(f, 0) == 87.5f);  // wdth
  CHECK(AFont_getAxisTag(f, 1) == 0x77676874 && AFont_getAxisValue(f, 1) == 100.0f);  // wght
  AFont_close(f);
  f = ASystemFontIterator_next(it);
  CHECK(is_font(f, "/system/fonts/Bold.ttf", 0, 700, 1, 0, 0));
  AFont_close(f);
  f = ASystemFontIterator_next(it);  // Missing.ttf is not there, and a family has no font
  CHECK(is_font(f, "/system/fonts/Cjk.ttc", "ja", 400, 0, 2, 0));
  AFont* kept = f;
  f = ASystemFontIterator_next(it);
  CHECK(is_font(f, "/product/fonts/Oem.ttf", 0, 400, 0, 0, 0));
  AFont_close(f);
  CHECK(!ASystemFontIterator_next(it) && !ASystemFontIterator_next(it));
  ASystemFontIterator_close(it);
  CHECK(is_font(kept, "/system/fonts/Cjk.ttc", "ja", 400, 0, 2, 0));  // its own, whatever the iterator becomes
  AFont_close(kept);
  AFont_close(0);
  ASystemFontIterator_close(0);
  void* m = AFontMatcher_create();
  CHECK(m);
  AFontMatcher_setStyle(m, 700, 1), AFontMatcher_setLocales(m, "ja,en"), AFontMatcher_setFamilyVariant(m, 2);
  AFontMatcher_destroy(m);
  AFontMatcher_destroy(0);
  return 0;
}
int no_fonts(void) {  // without files either, or with one that is cut
  void* it = ASystemFontIterator_open();
  CHECK(it && !ASystemFontIterator_next(it));
  ASystemFontIterator_close(it);
  return 0;
}

// --- AObbScanner ---
extern void *AObbScanner_getObbInfo(const char*), AObbInfo_delete(void*);
extern const char* AObbInfo_getPackageName(void*);
extern int32_t AObbInfo_getVersion(void*), AObbInfo_getFlags(void*);

static uint8_t file[40000];
static void put32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i)); }
// 16 bytes of content, then ObbFile::writeTo's footer; the whole size.
static size_t obb(const char* package, uint32_t name_length) {
  const size_t n = strlen(package);
  uint8_t* p = file + 16;
  memset(file, 0x5A, 16);
  put32(p, 1), put32(p + 4, 7), put32(p + 8, 1);
  memset(p + 12, 0x11, 8);  // the salt
  put32(p + 20, name_length);
  memcpy(p + 24, package, n);
  put32(p + 24 + n, (uint32_t)(24 + n)), put32(p + 28 + n, 0x01059983);
  return 16 + 32 + n;
}
static void* scan(const char* path, const void* bytes, size_t size) {
  const int fd = open(path, 01 | 0100 | 01000, 0600);
  if (fd < 0 || write(fd, bytes, size) != (int64_t)size) return (void*)-1;
  close(fd);
  return AObbScanner_getObbInfo(path);
}
int obb_files(const char* path) {
  size_t size = obb("com.example.game", 16);
  void* info = scan(path, file, size);
  CHECK(info && info != (void*)-1);
  CHECK(!strcmp(AObbInfo_getPackageName(info), "com.example.game") && AObbInfo_getVersion(info) == 7 && AObbInfo_getFlags(info) == 1);
  AObbInfo_delete(info);
  AObbInfo_delete(0);
  for (size_t cut = 0; cut < size; ++cut) CHECK(!scan(path, file, cut));  // the footer is the end of the file
  for (size_t skip = 1; skip <= 16; ++skip) {  // without a part of the content
    info = scan(path, file + skip, size - skip);
    CHECK(info && info != (void*)-1);
    AObbInfo_delete(info);
  }
  // Lengths of the name: up to what the footer has.
  static const struct { uint32_t length; int good; } names[] = {{0, 0}, {1, 1}, {16, 1}, {17, 0}, {0x7FFFFFFF, 0}, {0xFFFFFFFF, 0}};
  for (int i = 0; i < 6; ++i) {
    size = obb("com.example.game", names[i].length);
    info = scan(path, file, size);
    CHECK(names[i].good ? info && strlen(AObbInfo_getPackageName(info)) == names[i].length : !info);
    AObbInfo_delete(info);
  }
  // Sizes of the footer: at least 25 bytes, at most 32768 and the file.
  static const uint32_t footers[] = {0, 24, 41, 32769, 0x7FFFFFFF, 0xFFFFFFFF};
  for (int i = 0; i < 6; ++i) {
    size = obb("com.example.game", 16);
    put32(file + size - 8, footers[i]);
    CHECK(!scan(path, file, size));
  }
  size = obb("com.example.game", 16);
  put32(file + 16, 2);  // another version of the footer
  CHECK(!scan(path, file, size));
  memset(file, 0, sizeof file);  // 32769 bytes, in a file that has them
  put32(file + sizeof file - 8, 32769), put32(file + sizeof file - 4, 0x01059983);
  put32(file + sizeof file - 8 - 32769, 1), put32(file + sizeof file - 8 - 32769 + 20, 1);
  CHECK(!scan(path, file, sizeof file));
  put32(file + sizeof file - 8, 32768), memset(file + sizeof file - 8 - 32769, 0, 32), put32(file + sizeof file - 8 - 32768, 1);
  put32(file + sizeof file - 8 - 32768 + 20, 3), memcpy(file + sizeof file - 8 - 32768 + 24, "abc", 3);
  info = scan(path, file, sizeof file);
  CHECK(info && !strcmp(AObbInfo_getPackageName(info), "abc"));
  AObbInfo_delete(info);
  unlink(path);
  CHECK(!AObbScanner_getObbInfo(path) && !AObbScanner_getObbInfo(0));
  return 0;
}

// --- ADisplayLuts ---
extern void *ADisplayLutsEntry_createEntry(float*, int32_t, int32_t, int32_t), ADisplayLutsEntry_destroy(void*);
extern int32_t ADisplayLutsEntry_getDimension(const void*), ADisplayLutsEntry_getSize(const void*), ADisplayLutsEntry_getSamplingKey(const void*);
extern const float* ADisplayLutsEntry_getBuffer(const void*);
extern void *ADisplayLuts_create(void), ADisplayLuts_setEntries(void*, void**, int32_t), ADisplayLuts_destroy(void*);
int display_luts(void) {
  float values[3 * 27];
  for (int i = 0; i < 81; ++i) values[i] = (float)i / 80;
  void* one = ADisplayLutsEntry_createEntry(values, 32, 1, 1);
  void* three = ADisplayLutsEntry_createEntry(values, 81, 3, 0);
  values[5] = -1;  // the entries have their own
  CHECK(ADisplayLutsEntry_getDimension(one) == 1 && ADisplayLutsEntry_getSize(one) == 32 && ADisplayLutsEntry_getSamplingKey(one) == 1);
  CHECK(ADisplayLutsEntry_getDimension(three) == 3 && ADisplayLutsEntry_getSize(three) == 3 && ADisplayLutsEntry_getSamplingKey(three) == 0);
  CHECK(ADisplayLutsEntry_getBuffer(one)[5] == 5.0f / 80 && ADisplayLutsEntry_getBuffer(three)[80] == 1.0f);
  void* luts = ADisplayLuts_create();
  void* both[2] = {one, three};
  CHECK(luts);
  ADisplayLuts_setEntries(luts, both, 2);
  ADisplayLutsEntry_destroy(one);  // the tables still have it
  ADisplayLuts_setEntries(luts, &three, 1);
  ADisplayLuts_setEntries(luts, 0, 0);
  ADisplayLuts_setEntries(luts, &three, 1);
  ADisplayLuts_destroy(luts);
  CHECK(ADisplayLutsEntry_getBuffer(three)[40] == 0.5f);
  ADisplayLutsEntry_destroy(three);
  ADisplayLutsEntry_destroy(0), ADisplayLuts_destroy(0);
  return 0;
}

// --- ANpuManager: no "npu" service, ENOSYS ---
extern void *ANpuManager_AllocRequest_create(void), ANpuManager_AllocRequest_free(void*);
extern void ANpuManager_AllocRequest_setCookie(void*, void*, void (*)(void*)), ANpuManager_AllocRequest_setDeviceNumber(void*, int32_t);
extern void ANpuManager_AllocRequest_setBufferType(void*, int8_t), ANpuManager_AllocRequest_setSize(void*, int64_t);
extern void ANpuManager_AllocRequest_setBufferPriority(void*, int32_t), ANpuManager_AllocRequest_setProtectionFlags(void*, int32_t);
extern void ANpuManager_AllocRequest_setFileSegmentToLoad(void*, int, int64_t, int64_t, int64_t);
extern void ANpuManager_AllocRequest_setOnAlloc(void*, void (*)(void*, int, void*)), ANpuManager_AllocRequest_setOnPreempt(void*, void (*)(void*));
extern int ANpuManager_isSupported(void* const*, size_t, _Bool*);
extern void ANpuManager_allocAsync(void* const*, size_t);
extern int ANpuBuffer_free(void* const*, size_t), ANpuBuffer_setPriority(void*, int32_t);
static int allocated, failures, deleted;
static void on_alloc(void* cookie, int error, void* buffer) {
  if (!buffer && error == 38 && cookie == &allocated) ++failures;
  ++allocated;
}
static void delete_cookie(void* cookie) { if (cookie == &allocated) ++deleted; }
int npu(const char* path) {
  allocated = failures = deleted = 0;
  void* r[2] = {ANpuManager_AllocRequest_create(), ANpuManager_AllocRequest_create()};
  const int fd = open(path, 02 | 0100, 0600), other = open(path, 02);
  CHECK(r[0] && r[1] && fd >= 0 && other >= 0);
  for (int i = 0; i < 2; ++i) {
    ANpuManager_AllocRequest_setCookie(r[i], &allocated, delete_cookie);
    ANpuManager_AllocRequest_setDeviceNumber(r[i], 0), ANpuManager_AllocRequest_setBufferType(r[i], 2);
    ANpuManager_AllocRequest_setSize(r[i], 4096), ANpuManager_AllocRequest_setBufferPriority(r[i], 500);
    ANpuManager_AllocRequest_setProtectionFlags(r[i], 1), ANpuManager_AllocRequest_setOnAlloc(r[i], on_alloc);
    ANpuManager_AllocRequest_setOnPreempt(r[i], 0);
  }
  ANpuManager_AllocRequest_setCookie(r[0], &allocated, delete_cookie);  // the one before goes
  CHECK(deleted == 1);
  ANpuManager_AllocRequest_setFileSegmentToLoad(r[0], fd, 0, 16, 0);
  ANpuManager_AllocRequest_setFileSegmentToLoad(r[0], other, 0, 16, 0);  // the first descriptor is closed
  CHECK(fcntl(fd, 1) == -1 && fcntl(other, 1) >= 0);
  _Bool supported[2] = {1, 1};
  errno = 0;
  CHECK(ANpuManager_isSupported(r, 2, supported) == -1 && errno == 38 && supported[0]);  // left as they were
  ANpuManager_allocAsync(r, 2);
  CHECK(allocated == 2 && failures == 2);
  ANpuManager_AllocRequest_free(r[0]), ANpuManager_AllocRequest_free(r[1]), ANpuManager_AllocRequest_free(0);
  CHECK(deleted == 3 && fcntl(other, 1) == -1);
  errno = 0;
  CHECK(ANpuBuffer_free(0, 0) == -1 && errno == 38);
  unlink(path);
  return 0;
}

// --- The services, none of which is there ---
extern int32_t APermissionManager_checkPermission(const char*, int32_t, uint32_t, int32_t*);
extern void* AStorageManager_new(void);
extern void AStorageManager_delete(void*);
extern int ASharedMemory_dupFromJava(void*, void*);
extern int32_t AActivityManager_getRunningAppProcesses(void**), AActivityManager_registerProcessObserver(void*), AActivityManager_getUidImportance(uint32_t);
extern _Bool AActivityManager_isUidActive(uint32_t);
extern void *AActivityManager_addUidImportanceListener(void (*)(uint32_t, int32_t, void*), int32_t, void*), AActivityManager_removeUidImportanceListener(void*);
extern void *AActivityManager_createProcessObserver(void*), AActivityManager_destroyProcessObserver(void*);
extern void AActivityManager_ProcessObserver_setOnProcessDied(void*, void (*)(int32_t, int32_t, void*)), AActivityManager_unregisterProcessObserver(void*);
extern void *ADynamicInstrumentationManager_TargetProcess_create(uint32_t, int32_t, const char*), ADynamicInstrumentationManager_TargetProcess_destroy(const void*);
extern void* ADynamicInstrumentationManager_MethodDescriptor_create(const char*, const char*, const char**, size_t);
extern void ADynamicInstrumentationManager_MethodDescriptor_destroy(const void*);
extern int32_t ADynamicInstrumentationManager_getExecutableMethodFileOffsets(const void*, const void*, const void**);
static void died(int32_t pid, int32_t uid, void* cookie) {}
static void importance(uint32_t uid, int32_t value, void* cookie) {}
int no_services(void) {
  int32_t result = 5;
  CHECK(APermissionManager_checkPermission("android.permission.INTERNET", 1, 10000, &result) == -2 && result == 5);
  CHECK(!AStorageManager_new());
  AStorageManager_delete(0);
  CHECK(ASharedMemory_dupFromJava(0, 0) == -1);
  void* list = 0;
  CHECK(AActivityManager_getRunningAppProcesses(0) == -22 && AActivityManager_getRunningAppProcesses(&list) == -38 && !list);
  CHECK(!AActivityManager_isUidActive(10000) && AActivityManager_getUidImportance(10000) == 100);
  CHECK(!AActivityManager_addUidImportanceListener(importance, 400, 0));
  AActivityManager_removeUidImportanceListener(0);
  void* o = AActivityManager_createProcessObserver(&result);
  CHECK(o && AActivityManager_registerProcessObserver(0) == -22 && AActivityManager_registerProcessObserver(o) == -22);  // no callback
  AActivityManager_ProcessObserver_setOnProcessDied(o, died), AActivityManager_ProcessObserver_setOnProcessDied(0, died);
  CHECK(AActivityManager_registerProcessObserver(o) == -1);
  AActivityManager_unregisterProcessObserver(o), AActivityManager_destroyProcessObserver(o), AActivityManager_destroyProcessObserver(0);
  const char* parameters[2] = {"int", "java.lang.String"};
  void* target = ADynamicInstrumentationManager_TargetProcess_create(1000, 1, "system_server");
  void* method = ADynamicInstrumentationManager_MethodDescriptor_create("android.os.Handler", "post", parameters, 2);
  const void* offsets = &result;
  CHECK(target && method && ADynamicInstrumentationManager_getExecutableMethodFileOffsets(target, method, &offsets) == -38 && offsets == &result);
  ADynamicInstrumentationManager_TargetProcess_destroy(target), ADynamicInstrumentationManager_MethodDescriptor_destroy(method);
  ADynamicInstrumentationManager_TargetProcess_destroy(0), ADynamicInstrumentationManager_MethodDescriptor_destroy(0);
  return 0;
}
