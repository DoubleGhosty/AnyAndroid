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
// GetMethodID 33, CallIntMethodA 51: ByteBuffer.getInt, big-endian). It then checks AF_UNIX from
// native code (unix_check, logged: 0 when every check passed), and files (files_check, likewise).
// Last, it waits for a thread it starts, which calls Java meanwhile, then loads the library again.
#include <stdarg.h>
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

// AF_UNIX (G4): bionic's declarations, LP64.
struct sockaddr_un { unsigned short sun_family; char sun_path[108]; };
struct iovec { void* iov_base; size_t iov_len; };
struct msghdr { void* msg_name; unsigned msg_namelen; struct iovec* msg_iov; size_t msg_iovlen; void* msg_control;
                size_t msg_controllen; int msg_flags; };
extern int socket(int, int, int);
extern int socketpair(int, int, int, int[2]);
extern int bind(int, const void*, unsigned);
extern int listen(int, int);
extern int accept(int, void*, unsigned*);
extern int connect(int, const void*, unsigned);
extern int getsockname(int, void*, unsigned*);
extern int getsockopt(int, int, int, void*, unsigned*);
extern int getpid(void);
extern long send(int, const void*, size_t, int);
extern long recv(int, void*, size_t, int);
extern long sendto(int, const void*, size_t, int, const void*, unsigned);
extern long recvfrom(int, void*, size_t, int, void*, unsigned*);
extern long sendmsg(int, const struct msghdr*, int);
extern long recvmsg(int, struct msghdr*, int);
extern long read(int, void*, size_t);
extern long readv(int, const struct iovec*, int);
extern long writev(int, const struct iovec*, int);
extern int memcmp(const void*, const void*, size_t);
extern void* memcpy(void*, const void*, size_t);
extern size_t strlen(const char*);
#define AF_UNIX 1
#define SOCK_STREAM 1
#define SOCK_DGRAM 2
#define SOCK_SEQPACKET 5
#define MSG_TRUNC 0x20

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
typedef jint (*CallIntMethodFn)(JNIEnv*, jobject, jmethodID, ...);
typedef jint (*CallIntMethodVFn)(JNIEnv*, jobject, jmethodID, va_list);

// The ABI this library was built for (lib/x86_64, or lib/arm64-v8a run by translation).
#if defined(__aarch64__)
static const char kAbi[] = "arm64-v8a";
#else
static const char kAbi[] = "x86_64";
#endif

// CallIntMethodV with this library's own va_list (AAPCS64's on arm64).
static jint call_int_v(JNIEnv* env, jobject obj, jmethodID m, ...) {
  va_list ap;
  va_start(ap, m);
  jint r = ((CallIntMethodVFn)(*env)[50])(env, obj, m, ap);
  va_end(ap);
  return r;
}

static unsigned char direct_bytes[16] = {0x12, 0x34, 0x56, 0x78};

static jint add(JNIEnv* env, jclass cls, jint a, jint b) { return a + b; }

// A block of this library's memory, which Java reads and writes by its address.
int64_t Java_com_anyandroid_samples_nativelib_MainActivity_allocate(JNIEnv* env, jclass cls) {
  jint* block = malloc(2 * sizeof(jint));
  if (block) {
    block[0] = 0x12345678;
    block[1] = 0;
  }
  return (int64_t)(uintptr_t)block;
}

void Java_com_anyandroid_samples_nativelib_MainActivity_release(JNIEnv* env, jclass cls, int64_t address) {
  jint* block = (jint*)(uintptr_t)address;
  __android_log_print(ANDROID_LOG_INFO, "native-lib", "bloc lu et écrit par son adresse : 0x%x 0x%x", block[0], block[1]);
  free(block);
}

// @CriticalNative: neither the JNIEnv nor the class; on x86_64 the last two integers are on the stack.
int64_t Java_com_anyandroid_samples_nativelib_MainActivity_critical(int64_t a, jint b, int64_t c, float d, double e, jint f,
                                                                    jint g, jint h, int64_t i, jint j) {
  int64_t r = a + b * 10 + c * 100 + (int64_t)(d * 2) + (int64_t)(e * 4) + f * 1000 + g * 10000 + h * 100000 + i +
              (int64_t)j * 1000000;
  __android_log_print(ANDROID_LOG_INFO, "native-lib", "@CriticalNative : %lld", (long long)r);
  return r;
}

// 10 doubles, 24 longs and a float: more than the registers hold, doubles on the stack before the last integers of
// registers (x86_64: 20 integers and 3 others on the stack; arm64: 18 and 3).
#define EACH_D(X) X(1) X(2) X(3) X(4) X(5) X(6) X(7) X(8) X(9) X(10)
#define EACH_J(X) X(11) X(12) X(13) X(14) X(15) X(16) X(17) X(18) X(19) X(20) X(21) X(22) X(23) X(24) X(25) X(26) X(27) \
  X(28) X(29) X(30) X(31) X(32) X(33) X(34)
#define PARAM_D(k) , double a##k
#define PARAM_J(k) , int64_t a##k
#define TERM(k) +(int64_t)(a##k * 2) * k
int64_t Java_com_anyandroid_samples_nativelib_MainActivity_many(JNIEnv* env, jclass cls EACH_D(PARAM_D) EACH_J(PARAM_J), float last) {
  return 0 EACH_D(TERM) EACH_J(TERM) + (int64_t)(last * 4);
}
typedef jmethodID (*GetStaticMethodIDFn)(JNIEnv*, jclass, const char*, const char*);
typedef int64_t (*CallStaticLongMethodAFn)(JNIEnv*, jclass, jmethodID, const jvalue*);
static void call_many(JNIEnv* env, jclass cls) {
  jmethodID m = ((GetStaticMethodIDFn)(*env)[113])(env, cls, "many", "(DDDDDDDDDDJJJJJJJJJJJJJJJJJJJJJJJJF)J");
  jvalue v[35];
  int64_t expected = 0;
  for (int k = 1; k <= 34; ++k) {  // k / 2 as a double, k * 10^9 as a long
    double d = k * 0.5;
    if (k <= 10) memcpy(&v[k - 1], &d, 8);
    else v[k - 1].j = k * 1000000000LL;
    expected += k <= 10 ? (int64_t)k * k : 2 * k * v[k - 1].j;
  }
  float last = 0.75f;
  memcpy(&v[34], &last, 4);
  int64_t r = m ? ((CallStaticLongMethodAFn)(*env)[134])(env, cls, m, v) : -1;
  __android_log_print(ANDROID_LOG_INFO, "native-lib", "35 arguments : %lld (%s)", (long long)r,
                      r == expected + 3 ? "attendu" : "faux");
}

// A frame of 600 KB whose first byte used is the lowest: the whole stack is there on Linux, without a page touched
// in order. The compiler must not split the write from the frame.
__attribute__((noinline)) static int large_frame(int value) {
  volatile char block[600 * 1024];
  block[0] = (char)value;
  return block[0] + 1;
}

static __thread int calls;
static long reload_thread;  // started by JNI_OnLoad (load_again)
extern int pthread_join(long, void**);

jstring Java_com_anyandroid_samples_nativelib_MainActivity_stringFromJNI(JNIEnv* env, jclass cls, jint value) {
  void* after_load = NULL;
  if (reload_thread && pthread_join(reload_thread, &after_load) == 0) {
    reload_thread = 0;
    __android_log_print(ANDROID_LOG_INFO, "native-lib", "second chargement : %ld", (long)after_load);
  }
  call_many(env, cls);
  __android_log_print(ANDROID_LOG_INFO, "native-lib", "trame de 600 Ko : %d", large_frame(41));
  char* text = malloc(128);
  if (!text) return NULL;
  snprintf(text, 128, "Bonjour du code natif : %d (%s)", value, kAbi);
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

// Files from native code: 0, or the number of the first check that failed. A FIFO of the data
// directory between two threads (each open waits for the other), the system image through glob and
// nftw, the data directory through scandir.
typedef struct { size_t pathc, matchc, offs; int flags; char** pathv; void* functions[6]; } glob_t;
struct FTW { int base, level; };
struct dirent { uint64_t ino; int64_t off; unsigned short reclen; unsigned char type; char name[256]; };
struct pollfd { int fd; short events, revents; };
extern int mkfifo(const char*, unsigned);
extern int poll(struct pollfd*, unsigned long, int);
extern int pthread_create(long*, const void*, void* (*)(void*), void*);
extern int glob(const char*, int, int (*)(const char*, int), glob_t*);
extern void globfree(glob_t*);
extern int nftw(const char*, int (*)(const char*, const void*, int, struct FTW*), int, int);
extern int scandir(const char*, struct dirent***, int (*)(const struct dirent*), int (*)(const struct dirent**, const struct dirent**));
extern int alphasort(const struct dirent**, const struct dirent**);
extern char* strstr(const char*, const char*);
static const char kFifo[] = "/data/data/com.anyandroid.samples.nativelib/fifo";
static void* write_fifo(void* unused) {
  int fd = open(kFifo, 1 /* O_WRONLY */);
  long n = fd < 0 ? -1 : write(fd, "salut", 5);
  if (fd >= 0) close(fd);
  return (void*)n;
}
static int fonts, deepest;
static int count_font(const char* path, const void* stat, int type, struct FTW* at) {
  if (type == 0 && strstr(path + at->base, "Roboto")) ++fonts;
  if (at->level > deepest) deepest = at->level;
  return 0;
}
static int named_fifo(const struct dirent* e) { return strstr(e->name, "fifo") != NULL; }
static int files_check(void) {
  char buf[16] = {0};
  long thread;
  void* written = NULL;
  unlink(kFifo);
  if (mkfifo(kFifo, 0600) != 0) return 1;
  if (pthread_create(&thread, NULL, write_fifo, NULL) != 0) return 2;
  int fd = open(kFifo, 0 /* O_RDONLY */);
  struct pollfd p = {fd, 1 /* POLLIN */, 0};
  if (fd < 0 || poll(&p, 1, 10000) != 1) return 3;
  if (read(fd, buf, sizeof buf) != 5 || memcmp(buf, "salut", 5) != 0) return 4;
  if (pthread_join(thread, &written) != 0 || (long)written != 5) return 5;
  if (read(fd, buf, sizeof buf) != 0 || close(fd) != 0) return 6;  // no writer is left
  struct dirent** list;
  int n = scandir("/data/data/com.anyandroid.samples.nativelib", &list, named_fifo, alphasort);
  if (n != 1 || list[0]->type != 1 /* DT_FIFO */) return 7;
  free(list[0]);
  free(list);
  unlink(kFifo);
  glob_t g;
  if (glob("/system/f?nts/Roboto*.tt[fc]", 0, NULL, &g) != 0 || g.pathc == 0) return 8;
  size_t found = g.pathc;
  globfree(&g);
  if (nftw("/system/fonts", count_font, 8, 1 /* FTW_PHYS */) != 0 || (size_t)fonts < found || deepest != 1) return 9;
  return 0;
}

// AF_UNIX from native code: 0, or the number of the first check that failed. A connected pair,
// a socket named by a path (bind, listen, connect, accept, the names Linux reports), a datagram to
// an abstract name from an autobound socket, a descriptor passed with SCM_RIGHTS, and the
// records of SOCK_SEQPACKET, SO_TYPE and SO_PEERCRED; read, write, readv and writev keep the same
// records and datagrams as recv and send.
static int unix_check(void) {
  char buf[64];
  int pair[2];
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0) return 1;
  if (send(pair[0], "ping", 4, 0) != 4 || recv(pair[1], buf, sizeof buf, 0) != 4 || memcmp(buf, "ping", 4) != 0) return 2;
  // A path: the socket node is in the data directory.
  const char* path = "/data/data/com.anyandroid.samples.nativelib/sock";
  unlink(path);
  struct sockaddr_un addr = {AF_UNIX, {0}};
  memcpy(addr.sun_path, path, strlen(path) + 1);
  unsigned len = (unsigned)(2 + strlen(path) + 1);
  int server = socket(AF_UNIX, SOCK_STREAM, 0), client = socket(AF_UNIX, SOCK_STREAM, 0);
  if (server < 0 || client < 0 || bind(server, &addr, len) != 0 || listen(server, 4) != 0) return 3;
  if (connect(client, &addr, len) != 0) return 4;
  struct sockaddr_un peer;
  unsigned peer_len = sizeof peer;
  int conn = accept(server, &peer, &peer_len);
  if (conn < 0 || peer.sun_family != AF_UNIX || peer_len != 2) return 5;  // an unnamed client
  struct sockaddr_un name;
  unsigned name_len = sizeof name;
  if (getsockname(server, &name, &name_len) != 0 || name_len != len || memcmp(name.sun_path, path, strlen(path) + 1) != 0) return 6;
  if (send(client, "pong", 4, 0) != 4 || recv(conn, buf, sizeof buf, 0) != 4 || memcmp(buf, "pong", 4) != 0) return 7;
  // SCM_RIGHTS: a file's descriptor sent over the pair; the one received reads the same file.
  const char* file = "/data/data/com.anyandroid.samples.nativelib/passed.txt";
  int fd = open(file, O_RDWR | O_CREAT | O_TRUNC, 0600);
  if (fd < 0 || write(fd, "fichier", 7) != 7) return 8;
  char x = 'x';
  struct iovec iov = {&x, 1};
  union { char bytes[24]; size_t align; } control = {{0}};
  size_t clen = 16 + 4;
  int level = 1, type = 1;  // SOL_SOCKET, SCM_RIGHTS
  memcpy(control.bytes, &clen, 8);
  memcpy(control.bytes + 8, &level, 4);
  memcpy(control.bytes + 12, &type, 4);
  memcpy(control.bytes + 16, &fd, 4);
  struct msghdr out = {0, 0, &iov, 1, control.bytes, 24, 0};
  if (sendmsg(pair[0], &out, 0) != 1) return 9;
  union { char bytes[24]; size_t align; } got = {{0}};
  struct msghdr in = {0, 0, &iov, 1, got.bytes, sizeof got.bytes, 0};
  x = 0;
  if (recvmsg(pair[1], &in, 0) != 1 || x != 'x' || in.msg_controllen < 20) return 10;
  int received;
  memcpy(&received, got.bytes + 16, 4);
  if (received == fd || received < 0 || pread(received, buf, 7, 0) != 7 || memcmp(buf, "fichier", 7) != 0) return 11;
  close(received);
  close(fd);
  unlink(file);
  // An abstract name and an autobound sender ("\0" and five hex digits).
  struct sockaddr_un abs = {AF_UNIX, {0}};
  memcpy(abs.sun_path, "\0aa-native", 10);
  int d1 = socket(AF_UNIX, SOCK_DGRAM, 0), d2 = socket(AF_UNIX, SOCK_DGRAM, 0);
  if (d1 < 0 || d2 < 0 || bind(d1, &abs, 2 + 10) != 0 || bind(d2, &abs, 2) != 0) return 12;
  if (sendto(d2, "data", 4, 0, &abs, 2 + 10) != 4) return 13;
  struct sockaddr_un from;
  unsigned from_len = sizeof from;
  if (recvfrom(d1, buf, sizeof buf, 0, &from, &from_len) != 4 || from_len != 2 + 6 || from.sun_path[0] != 0) return 14;
  // SOCK_SEQPACKET: records kept whole, one cut short reported (MSG_TRUNC).
  int seq[2];
  if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, seq) != 0) return 15;
  if (send(seq[0], "un", 2, 0) != 2 || send(seq[0], "deux", 4, 0) != 4) return 16;
  if (recv(seq[1], buf, sizeof buf, 0) != 2) return 17;
  struct iovec small = {buf, 2};
  struct msghdr cut = {0, 0, &small, 1, 0, 0, 0};
  if (recvmsg(seq[1], &cut, 0) != 2 || !(cut.msg_flags & MSG_TRUNC)) return 18;
  // SO_TYPE of the record socket; SO_PEERCRED of a connected one: this process.
  int sock_type = 0;
  unsigned type_len = sizeof sock_type;
  if (getsockopt(seq[0], 1, 3 /* SO_TYPE */, &sock_type, &type_len) != 0 || sock_type != SOCK_SEQPACKET) return 19;
  int cred[3] = {0, 0, 0};
  unsigned cred_len = sizeof cred;
  if (getsockopt(conn, 1, 17 /* SO_PEERCRED */, cred, &cred_len) != 0 || cred_len != 12 || cred[0] != getpid()) return 20;
  // A record per write, one for the whole of a writev; read and readv take one each.
  struct iovec two[2] = {{"trois", 5}, {"quatre", 6}};
  if (write(seq[0], "un", 2) != 2 || writev(seq[0], two, 2) != 11 || writev(seq[0], two, 1) != 5) return 21;
  if (read(seq[1], buf, sizeof buf) != 2 || memcmp(buf, "un", 2) != 0) return 22;
  if (read(seq[1], buf, sizeof buf) != 11 || memcmp(buf, "troisquatre", 11) != 0) return 23;
  struct iovec into[2] = {{buf, 2}, {buf + 8, 8}};
  if (readv(seq[1], into, 2) != 5 || memcmp(buf, "tr", 2) != 0 || memcmp(buf + 8, "ois", 3) != 0) return 24;
  int dgram[2];
  if (socketpair(AF_UNIX, SOCK_DGRAM, 0, dgram) != 0) return 25;
  if (writev(dgram[0], two, 2) != 11 || write(dgram[0], "fin", 3) != 3) return 26;
  if (read(dgram[1], buf, sizeof buf) != 11 || memcmp(buf, "troisquatre", 11) != 0 || read(dgram[1], buf, 2) != 2) return 27;
  close(dgram[0]);
  close(dgram[1]);
  int fds[] = {pair[0], pair[1], server, client, conn, d1, d2, seq[0], seq[1]};
  for (int i = 0; i < 9; ++i) close(fds[i]);
  unlink(path);
  return 0;
}

// A thread started by JNI_OnLoad, which waits (without JNI) until it could attach itself and find a
// method. It then loads the library again: that waits for the end of JNI_OnLoad (`loaded`).
extern int usleep(unsigned);
typedef jobject (*NewGlobalRefFn)(JNIEnv*, jobject);
typedef void (*CallStaticVoidMethodAFn)(JNIEnv*, jclass, jmethodID, const jvalue*);
typedef unsigned char (*ExceptionCheckFn)(JNIEnv*);
typedef void (*ExceptionFn)(JNIEnv*);  // ExceptionDescribe 16, ExceptionClear 17
static jclass reload;
static volatile int called_java, loaded;
static void* load_again(void* arg) {
  JavaVM* vm = arg;
  JNIEnv* env = NULL;
  if (((jint(*)(JavaVM*, JNIEnv**, void*))(*vm)[4])(vm, &env, NULL) != 0) return NULL;  // AttachCurrentThread
  jmethodID again = ((GetMethodIDFn)(*env)[113])(env, reload, "again", "()V");         // GetStaticMethodID
  called_java = again != NULL;
  long after_load = 0;
  if (again) {
    ((CallStaticVoidMethodAFn)(*env)[143])(env, reload, again, NULL);
    after_load = loaded;
  }
  if (((ExceptionCheckFn)(*env)[228])(env)) {
    after_load = -1;
    ((ExceptionFn)(*env)[16])(env);
    ((ExceptionFn)(*env)[17])(env);
  }
  ((jint(*)(JavaVM*))(*vm)[5])(vm);  // DetachCurrentThread
  return (void*)after_load;
}
static int thread_check(JavaVM* vm, JNIEnv* env) {
  jclass found = ((FindClassFn)(*env)[6])(env, "com/anyandroid/samples/nativelib/Reload");
  reload = found ? ((NewGlobalRefFn)(*env)[21])(env, found) : NULL;
  if (!reload || pthread_create(&reload_thread, NULL, load_again, vm) != 0) return -1;
  for (int i = 0; i < 3000 && !called_java; ++i) usleep(1000);
  return called_java;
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
    // The same method through the variadic and the va_list forms.
    jint by_varargs = get_int ? ((CallIntMethodFn)(*env)[49])(env, buffer, get_int, 0) : 0;
    jint by_va_list = get_int ? call_int_v(env, buffer, get_int, 0) : 0;
    __android_log_print(ANDROID_LOG_INFO, "native-lib", "JNI variadique : 0x%x, va_list : 0x%x (%s)", (unsigned)by_varargs,
                        (unsigned)by_va_list, kAbi);
  }
  __android_log_print(ANDROID_LOG_INFO, "native-lib", "AF_UNIX : %d", unix_check());
  __android_log_print(ANDROID_LOG_INFO, "native-lib", "fichiers et répertoires : %d", files_check());
  __android_log_print(ANDROID_LOG_INFO, "native-lib", "fil lancé par JNI_OnLoad : %d", thread_check(vm, env));
  usleep(50000);  // for its System.load to come before the end
  loaded = 1;
  return JNI_VERSION_1_6;
}
