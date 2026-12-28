// libnativesystem.so of the native-system sample: the system's fonts (android/system_fonts.h, font_matcher.h) and the
// services that libandroid gives native code, built by clang and lld without the NDK. The fonts of the iterator are
// compared with those of SystemFonts.getAvailableFonts(), which Java hands over, and each file is opened. What is found
// is logged.
#include <stddef.h>
#include <stdint.h>

typedef const void* const* JNIEnv;  // a pointer to the function table
typedef void* jobject;
typedef struct AFont AFont;

extern int __android_log_print(int, const char*, const char*, ...);
extern int snprintf(char*, size_t, const char*, ...), strcmp(const char*, const char*);
extern void *memset(void*, int, size_t), *memcpy(void*, const void*, size_t);
extern size_t strlen(const char*);
extern char* strrchr(const char*, int);
extern int open(const char*, int, ...), close(int), unlink(const char*), usleep(unsigned), getpid(void), gettid(void);
extern unsigned getuid(void);
extern long read(int, void*, size_t), write(int, const void*, size_t);
extern void* mmap(void*, size_t, int, int, int, long);
extern int munmap(void*, size_t);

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
extern void AFontMatcher_setLocales(void*, const char*);
extern AFont* AFontMatcher_match(const void*, const char*, const uint16_t*, uint32_t, uint32_t*);
extern int32_t APermissionManager_checkPermission(const char*, int32_t, uint32_t, int32_t*);
extern int32_t AActivityManager_getRunningAppProcesses(void**), AActivityManager_getUidImportance(uint32_t);
extern _Bool AActivityManager_isUidActive(uint32_t);
extern void AActivityManager_RunningAppProcessInfoList_destroy(const void*);
extern size_t AActivityManager_RunningAppProcessInfoList_getSize(const void*);
extern const void* AActivityManager_RunningAppProcessInfoList_get(const void*, size_t);
extern int32_t ARunningAppProcessInfo_getPid(const void*), ARunningAppProcessInfo_getImportance(const void*);
extern uint32_t ARunningAppProcessInfo_getUid(const void*);
extern const char* ARunningAppProcessInfo_getProcessName(const void*);
extern const char* const* ARunningAppProcessInfo_getPackageList(const void*, size_t*);
extern int ASharedMemory_dupFromJava(JNIEnv*, jobject);
extern size_t ASharedMemory_getSize(int);
extern void *AStorageManager_new(void), AStorageManager_delete(void*);
extern void AStorageManager_mountObb(void*, const char*, const char*, void (*)(const char*, int32_t, void*), void*);
extern int AStorageManager_isObbMounted(void*, const char*);
extern const char* AStorageManager_getMountedObbPath(void*, const char*);
extern void *AObbScanner_getObbInfo(const char*), AObbInfo_delete(void*);
extern const char* AObbInfo_getPackageName(void*);
extern int32_t AObbInfo_getVersion(void*);

#define LOG(...) __android_log_print(4, "native-system", __VA_ARGS__)
#define PACKAGE "com.anyandroid.samples.nativesystem"

// The functions of jni.h used here, by their place in the table.
#define FN(type, at) ((type)(*env)[at])
typedef jobject (*FindClass)(JNIEnv*, const char*);
typedef void* (*GetMethodID)(JNIEnv*, jobject, const char*, const char*);
typedef jobject (*CallObject)(JNIEnv*, jobject, void*, ...);
typedef int32_t (*CallInt)(JNIEnv*, jobject, void*, ...);
typedef float (*CallFloat)(JNIEnv*, jobject, void*, ...);
typedef void* (*OneObject)(JNIEnv*, jobject);
typedef int32_t (*ObjectSize)(JNIEnv*, jobject);
typedef jobject (*ArrayItem)(JNIEnv*, jobject, int32_t);
typedef const char* (*GetChars)(JNIEnv*, jobject, uint8_t*);
typedef void (*ReleaseChars)(JNIEnv*, jobject, const char*);
typedef int (*PushFrame)(JNIEnv*, int32_t);
static void* method(JNIEnv* env, jobject on, const char* name, const char* signature) {
  return FN(GetMethodID, 33)(env, FN(OneObject, 31 /* GetObjectClass */)(env, on), name, signature);
}
#define OBJECT(on, name, sig) FN(CallObject, 34)(env, on, method(env, on, name, sig))
#define INT(on, name) FN(CallInt, 49)(env, on, method(env, on, name, "()I"))
#define FLOAT(on, name) FN(CallFloat, 55)(env, on, method(env, on, name, "()F"))
#define STRING "()Ljava/lang/String;"

enum { MOST = 1000, LONG = 256 };
static char java_fonts[MOST][LONG];
static uint8_t seen[MOST];

// One line for a font, the same from Java and from libandroid. An axis' value is written in thousandths.
static void add_axis(char* line, uint32_t tag, float value) {
  const size_t n = strlen(line);
  snprintf(line + n, LONG - n, " %c%c%c%c=%d", tag >> 24, tag >> 16 & 255, tag >> 8 & 255, tag & 255, (int)(value * 1000));
}
static void java_font(JNIEnv* env, jobject font, char* line) {
  jobject path = OBJECT(OBJECT(font, "getFile", "()Ljava/io/File;"), "getPath", STRING);
  jobject style = OBJECT(font, "getStyle", "()Landroid/graphics/fonts/FontStyle;");
  jobject tags = OBJECT(OBJECT(font, "getLocaleList", "()Landroid/os/LocaleList;"), "toLanguageTags", STRING);
  const char *p = FN(GetChars, 169)(env, path, 0), *t = FN(GetChars, 169)(env, tags, 0);
  snprintf(line, LONG, "%s %d %d %d [%s]", p, INT(font, "getTtcIndex"), INT(style, "getWeight"), INT(style, "getSlant"), t);
  FN(ReleaseChars, 170)(env, path, p), FN(ReleaseChars, 170)(env, tags, t);
  jobject axes = OBJECT(font, "getAxes", "()[Landroid/graphics/fonts/FontVariationAxis;");
  for (int32_t i = 0, n = axes ? FN(ObjectSize, 171)(env, axes) : 0; i < n; ++i) {
    jobject axis = FN(ArrayItem, 173)(env, axes, i), tag = OBJECT(axis, "getTag", STRING);
    const uint8_t* c = (const uint8_t*)FN(GetChars, 169)(env, tag, 0);
    add_axis(line, (uint32_t)c[0] << 24 | (uint32_t)c[1] << 16 | (uint32_t)c[2] << 8 | c[3], FLOAT(axis, "getStyleValue"));
    FN(ReleaseChars, 170)(env, tag, (const char*)c);
  }
}
static void native_font(const AFont* f, char* line) {
  const char* locale = AFont_getLocale(f);
  snprintf(line, LONG, "%s %d %d %d [%s]", AFont_getFontFilePath(f), (int)AFont_getCollectionIndex(f), AFont_getWeight(f),
           AFont_isItalic(f), locale ? locale : "");
  for (uint32_t i = 0; i < AFont_getAxisCount(f); ++i) add_axis(line, AFont_getAxisTag(f, i), AFont_getAxisValue(f, i));
}
// Whether the file is a font: TrueType, OpenType, or a collection.
static _Bool is_font_file(const char* path) {
  uint8_t magic[4] = {0};
  const int fd = open(path, 0);
  const _Bool got = fd >= 0 && read(fd, magic, 4) == 4;
  if (fd >= 0) close(fd);
  const uint32_t m = (uint32_t)magic[0] << 24 | (uint32_t)magic[1] << 16 | (uint32_t)magic[2] << 8 | magic[3];
  return got && (m == 0x00010000 || m == 0x4F54544F || m == 0x74746366 || m == 0x74727565);
}

static _Bool fonts(JNIEnv* env, jobject set) {
  jobject all = OBJECT(set, "toArray", "()[Ljava/lang/Object;");
  const int32_t java = FN(ObjectSize, 171)(env, all);
  for (int32_t i = 0; i < java && i < MOST; ++i) {
    FN(PushFrame, 19)(env, 64);
    java_font(env, FN(ArrayItem, 173)(env, all, i), java_fonts[i]);
    FN(OneObject, 20 /* PopLocalFrame */)(env, 0);
  }
  int native = 0, same = 0, files = 0, unknown = 0;
  void* it = ASystemFontIterator_open();
  for (AFont* f; (f = ASystemFontIterator_next(it)); AFont_close(f), ++native) {
    char line[LONG];
    native_font(f, line);
    int found = 0;  // Java may have a font twice, which libandroid gives once
    for (int32_t i = 0; i < java && i < MOST; ++i) {
      if (!seen[i] && !strcmp(java_fonts[i], line)) seen[i] = 1, ++found;
    }
    same += found;
    if (!found) LOG("police inconnue de Java : %s", line), ++unknown;
    if (is_font_file(AFont_getFontFilePath(f))) ++files;
  }
  ASystemFontIterator_close(it);
  const _Bool good = native > 100 && !unknown && same == java && files == native;
  LOG("polices : les mêmes que Java %d, toutes ouvertes %d, plus de 100 %d", !unknown && same == java, files == native, native > 100);
  if (!good) LOG("polices : %d natives, %d de Java, %d communes, %d ouvertes", native, java, same, files);
  return good;
}

static void match(const char* family, int weight, _Bool italic, const char* locales, const uint16_t* text, uint32_t length) {
  void* m = AFontMatcher_create();
  AFontMatcher_setStyle(m, (uint16_t)weight, italic);
  if (locales) AFontMatcher_setLocales(m, locales);
  uint32_t run = 0;
  AFont* f = AFontMatcher_match(m, family, text, length, &run);
  char axes[LONG] = "";
  for (uint32_t i = 0; i < AFont_getAxisCount(f); ++i) add_axis(axes, AFont_getAxisTag(f, i), AFont_getAxisValue(f, i));
  LOG("%s %d %d, U+%04X : %s no %d, %d %d%s, %u sur %u", family, weight, italic, text[0], strrchr(AFont_getFontFilePath(f), '/') + 1,
      (int)AFont_getCollectionIndex(f), AFont_getWeight(f), AFont_isItalic(f), axes, run, length);
  AFont_close(f);
  AFontMatcher_destroy(m);
}

static int storage_thread, storage_state;
static void obb_state(const char* path, int32_t state, void* data) {
  storage_thread = gettid();
  __atomic_store_n(&storage_state, data == &storage_state ? state : -1, __ATOMIC_RELEASE);
}
static void storage(const char* folder) {
  char path[512];
  snprintf(path, sizeof path, "%s/main.7." PACKAGE ".obb", folder);
  uint8_t file[128];
  const uint32_t name = sizeof PACKAGE - 1;
  const uint32_t head[] = {1, 7, 0, 0, 0, name}, tail[] = {24 + name, 0x01059983};  // ObbFile's footer
  memcpy(file, head, 24), memcpy(file + 24, PACKAGE, name), memcpy(file + 24 + name, tail, 8);
  const int fd = open(path, 01 | 0100 | 01000, 0600);
  const _Bool written = write(fd, file, 32 + name) == (long)(32 + name);
  close(fd);
  void* info = AObbScanner_getObbInfo(path);
  LOG("OBB : écrit %d, version %d, paquet %s", written, AObbInfo_getVersion(info), AObbInfo_getPackageName(info));
  AObbInfo_delete(info);
  void* m = AStorageManager_new();
  AStorageManager_mountObb(m, path, 0, obb_state, &storage_state);
  for (int i = 0; i < 3000 && !__atomic_load_n(&storage_state, __ATOMIC_ACQUIRE); ++i) usleep(10000);
  LOG("OBB : monté %d, état %d, autre fil %d, chemin « %s »", AStorageManager_isObbMounted(m, path), storage_state,
      storage_thread != gettid(), AStorageManager_getMountedObbPath(m, path));
  AStorageManager_delete(m);
  unlink(path);
}

uint8_t Java_com_anyandroid_samples_nativesystem_MainActivity_check(JNIEnv* env, jobject type, jobject set, jobject memory, jobject obbs) {
  const _Bool good = fonts(env, set);
  static const uint16_t latin[] = {'A', 'b', 0x3042}, kana[] = {0x3042, 0x4E9C}, emoji[] = {0xD83D, 0xDE00}, arabic[] = {0x0628};
  match("sans-serif", 400, 0, 0, latin, 3);
  match("sans-serif", 700, 1, 0, latin, 2);
  match("serif", 700, 1, 0, latin, 2);
  match("monospace", 400, 0, 0, latin, 2);
  match("inconnue", 400, 0, 0, latin, 2);
  match("sans-serif", 400, 0, "ja-JP", kana, 2);
  match("sans-serif", 400, 0, "ko-KR,ja-JP", kana + 1, 1);
  match("sans-serif", 400, 0, 0, emoji, 2);
  match("sans-serif", 400, 0, 0, arabic, 1);

  int32_t internet = 5, camera = 5;
  const int32_t first = APermissionManager_checkPermission("android.permission.INTERNET", getpid(), getuid(), &internet);
  const int32_t second = APermissionManager_checkPermission("android.permission.CAMERA", getpid(), getuid(), &camera);
  LOG("permissions : INTERNET %d %d, CAMERA %d %d", first, internet, second, camera);

  void* list = 0;
  const int32_t status = AActivityManager_getRunningAppProcesses(&list);
  const size_t processes = AActivityManager_RunningAppProcessInfoList_getSize(list);
  for (size_t i = 0; i < processes; ++i) {
    const void* p = AActivityManager_RunningAppProcessInfoList_get(list, i);
    if (strcmp(ARunningAppProcessInfo_getProcessName(p), PACKAGE)) continue;
    size_t packages = 0;
    const char* const* names = ARunningAppProcessInfo_getPackageList(p, &packages);
    LOG("processus : %d, pid %d, %s, le même uid %d, importance %d, %d paquet, %s", status, ARunningAppProcessInfo_getPid(p) > 0, ARunningAppProcessInfo_getProcessName(p),
        ARunningAppProcessInfo_getUid(p) == getuid(), ARunningAppProcessInfo_getImportance(p), (int)packages, packages ? names[0] : "");
  }
  LOG("processus : au-delà %d", AActivityManager_RunningAppProcessInfoList_get(list, processes) != 0);
  AActivityManager_RunningAppProcessInfoList_destroy(list);
  LOG("uid : actif %d, importance %d", AActivityManager_isUidActive(getuid()), AActivityManager_getUidImportance(getuid()));

  const int fd = ASharedMemory_dupFromJava(env, memory);
  uint8_t* shared = mmap(0, 5000, 3, 1 /* MAP_SHARED */, fd, 0);
  jobject buffer = OBJECT(memory, "mapReadOnly", "()Ljava/nio/ByteBuffer;");
  const _Bool mapped = (intptr_t)shared != -1;
  const int from_java = mapped ? shared[0] : -1;
  if (mapped) shared[0] = 43;
  const int in_java = FN(CallInt, 40 /* CallByteMethod */)(env, buffer, method(env, buffer, "get", "()B")) & 255;
  LOG("mémoire : taille %d, octet de Java %d, vu de Java %d ; autre objet %d", (int)ASharedMemory_getSize(fd), from_java, in_java,
      ASharedMemory_dupFromJava(env, obbs));
  if (mapped) munmap(shared, 5000);
  close(fd);

  const char* folder = FN(GetChars, 169)(env, obbs, 0);
  storage(folder);
  FN(ReleaseChars, 170)(env, obbs, folder);
  return good;
}
