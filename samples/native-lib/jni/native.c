// libnative.so of the native-lib sample (lib/x86_64 of its APK), built by clang and lld for
// x86_64-linux-android26 without the NDK: the JNI tables are called through their standard
// indices (jni.h of the NDK: FindClass 6, NewStringUTF 167, RegisterNatives 215; JavaVM GetEnv 6).
// Its two native methods take both of ART's paths: add() is bound by RegisterNatives in
// JNI_OnLoad, stringFromJNI() is found by its Java_ symbol on its first call. stringFromJNI also
// writes and reads back a file of the application's data directory: native code runs without the
// runtime's lock, which the file shims take back for the VFS. Built with -fstack-protector-strong
// (its local arrays are guarded by %fs:0x28) and a __thread counter of its calls (ELF TLS).
// JNI_OnLoad also makes a direct ByteBuffer over a static array (NewDirectByteBuffer 229,
// GetDirectBufferAddress 230, GetDirectBufferCapacity 231) and reads it from Java (FindClass,
// GetMethodID 33, CallIntMethodA 51: ByteBuffer.getInt, big-endian).
#include <stddef.h>
#include <stdint.h>

typedef int32_t jint;
typedef void* jobject;
typedef jobject jclass;
typedef jobject jstring;
typedef const void* const* JNIEnv;  // a pointer to the function table
typedef const void* const* JavaVM;
typedef struct {
  const char* name;
  const char* signature;
  void* fnPtr;
} JNINativeMethod;
#define JNI_VERSION_1_6 0x00010006
#define JNI_ERR (-1)

extern int snprintf(char*, size_t, const char*, ...);
extern void* malloc(size_t);
extern void free(void*);
extern int __android_log_print(int, const char*, const char*, ...);
extern int open(const char*, int, ...);
extern long write(int, const void*, size_t);
extern long pread(int, void*, size_t, long);
extern int close(int);
extern int unlink(const char*);
#define O_RDWR 02
#define O_CREAT 0100
#define O_TRUNC 01000
#define ANDROID_LOG_INFO 4

typedef jint (*GetEnvFn)(JavaVM*, void**, jint);
typedef jclass (*FindClassFn)(JNIEnv*, const char*);
typedef jstring (*NewStringUTFFn)(JNIEnv*, const char*);
typedef jint (*RegisterNativesFn)(JNIEnv*, jclass, const JNINativeMethod*, jint);
typedef void* jmethodID;
typedef union {
  int64_t j;
  jint i;
} jvalue;
typedef jobject (*NewDirectByteBufferFn)(JNIEnv*, void*, int64_t);
typedef void* (*GetDirectBufferAddressFn)(JNIEnv*, jobject);
typedef int64_t (*GetDirectBufferCapacityFn)(JNIEnv*, jobject);
typedef jmethodID (*GetMethodIDFn)(JNIEnv*, jclass, const char*, const char*);
typedef jint (*CallIntMethodAFn)(JNIEnv*, jobject, jmethodID, const jvalue*);

static unsigned char direct_bytes[16] = {0x12, 0x34, 0x56, 0x78};

static jint add(JNIEnv* env, jclass cls, jint a, jint b) { return a + b; }

static __thread int calls;

jstring Java_com_anyandroid_samples_nativelib_MainActivity_stringFromJNI(JNIEnv* env, jclass cls, jint value) {
  char* text = malloc(128);
  if (!text) return NULL;
  snprintf(text, 128, "Bonjour du code natif : %d (%s)", value, "x86_64");
  const char* path = "/data/data/com.anyandroid.samples.nativelib/native.txt";
  int fd = open(path, O_CREAT | O_TRUNC | O_RDWR, 0600);
  char back[64] = {0};
  long n = fd < 0 ? -1 : write(fd, text, 24) == 24 ? pread(fd, back, sizeof(back) - 1, 0) : -1;
  if (fd >= 0) close(fd);
  unlink(path);
  __android_log_print(ANDROID_LOG_INFO, "native-lib", "fichier : %ld octets relus (%s), appel %d de ce fil", n, back,
                      ++calls);
  jstring s = ((NewStringUTFFn)(*env)[167])(env, text);
  free(text);
  return s;
}

jint JNI_OnLoad(JavaVM* vm, void* reserved) {
  JNIEnv* env = NULL;
  if (((GetEnvFn)(*vm)[6])(vm, (void**)&env, JNI_VERSION_1_6) != 0) return JNI_ERR;
  jclass cls = ((FindClassFn)(*env)[6])(env, "com/anyandroid/samples/nativelib/MainActivity");
  if (!cls) return JNI_ERR;
  static const JNINativeMethod methods[] = {{"add", "(II)I", (void*)add}};
  if (((RegisterNativesFn)(*env)[215])(env, cls, methods, 1) != 0) return JNI_ERR;
  __android_log_print(ANDROID_LOG_INFO, "native-lib", "JNI_OnLoad : %d méthode enregistrée", 1);
  jobject buffer = ((NewDirectByteBufferFn)(*env)[229])(env, direct_bytes, sizeof(direct_bytes));
  if (buffer) {
    void* address = ((GetDirectBufferAddressFn)(*env)[230])(env, buffer);
    int64_t capacity = ((GetDirectBufferCapacityFn)(*env)[231])(env, buffer);
    jclass bb = ((FindClassFn)(*env)[6])(env, "java/nio/ByteBuffer");
    jmethodID get_int = bb ? ((GetMethodIDFn)(*env)[33])(env, bb, "getInt", "(I)I") : NULL;
    jvalue at = {.i = 0};
    jint value = get_int ? ((CallIntMethodAFn)(*env)[51])(env, buffer, get_int, &at) : 0;
    __android_log_print(ANDROID_LOG_INFO, "native-lib", "tampon direct : même adresse %d, capacité %ld, getInt(0) 0x%x",
                        address == direct_bytes, (long)capacity, (unsigned)value);
  }
  return JNI_VERSION_1_6;
}
