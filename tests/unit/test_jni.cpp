// G1: JNI with the System V calling convention used by Android libraries.
//
// The native methods below are compiled as sysv_abi functions, exactly like
// code coming from an x86_64 Android .so, and registered with RegisterNatives.
// They must not use C++ exceptions (no unwind data for sysv_abi on MinGW).

#include <atomic>
#include <chrono>
#include <cstring>
#include <iterator>
#include <memory>
#include <string>
#include <thread>

#include "dex-engine/dex_file.h"
#include "dex-engine/jni.h"
#include "dex-engine/runtime.h"
#include "dex_writer.h"
#include "framework-bridge/bridge.h"
#include "smali.h"
#include "test.h"

using namespace aa;

namespace {

const char* kJniTest = R"SMALI(
.class public LJniTest;
.super Ljava/lang/Object;
.field public counter:I

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    return-void
.end method

.method public static native add(II)I
.end method
.method public static native mix(IJFDIIIIDFJ)D
.end method
.method public native greet(Ljava/lang/String;)Ljava/lang/String;
.end method
.method public static native fail()V
.end method
.method public static native sum([I)I
.end method
.method public native bump()I
.end method
.method public static native callBoom()I
.end method
.method public static native unregistered()V
.end method
.method public static native critical(JIJFDIIIJI)J
    .annotation build Ldalvik/annotation/optimization/CriticalNative;
    .end annotation
.end method
.method public static native fast(JI)J
    .annotation build Ldalvik/annotation/optimization/FastNative;
    .end annotation
.end method
.method public static native markedWithReference([I)I
    .annotation build Ldalvik/annotation/optimization/CriticalNative;
    .end annotation
.end method

.method public static twice(I)I
    .registers 2
    mul-int/lit8 v0, p0, 0x2
    return v0
.end method

.method public static boom()V
    .registers 2
    new-instance v0, Ljava/lang/RuntimeException;
    const-string v1, "boum Java"
    invoke-direct {v0, v1}, Ljava/lang/RuntimeException;-><init>(Ljava/lang/String;)V
    throw v0
.end method

.method public static catchFail()Ljava/lang/String;
    .registers 2
    :start
    invoke-static {}, LJniTest;->fail()V
    const-string v0, "pas d'exception"
    return-object v0
    :end
    .catch Ljava/lang/IllegalStateException; {:start .. :end} :handler
    :handler
    move-exception v0
    invoke-virtual {v0}, Ljava/lang/Throwable;->getMessage()Ljava/lang/String;
    move-result-object v0
    return-object v0
.end method

.method public static sumOf123()I
    .registers 4
    const/4 v0, 0x3
    new-array v0, v0, [I
    fill-array-data v0, :data
    invoke-static {v0}, LJniTest;->sum([I)I
    move-result v1
    return v1
    :data
    .array-data 4
        0x1 0x2 0x3
    .end array-data
.end method
)SMALI";

JNI_ABI jint native_add(JNIEnv*, jclass, jint a, jint b) { return a + b; }

JNI_ABI jdouble native_mix(JNIEnv*, jclass, jint a, jlong b, jfloat c, jdouble d, jint e, jint f, jint g, jint h,
                           jdouble i, jfloat j, jlong k) {
  return double(a) + double(b) + double(c) + d + e + f + g + h + i + double(j) + double(k);
}

// @CriticalNative: the arguments alone, the seventh and eighth integers on the stack.
JNI_ABI jlong native_critical(jlong a, jint b, jlong c, jfloat d, jdouble e, jint f, jint g, jint h, jlong i, jint j) {
  return a + b * 10 + c * 100 + jlong(d * 2) + jlong(e * 4) + f * 1000 + g * 10000 + h * 100000 + i + jlong(j) * 1000000;
}

JNI_ABI jlong native_fast(JNIEnv* env, jclass cls, jlong a, jint b) { return env && cls ? a + b : -1; }

JNI_ABI jstring native_greet(JNIEnv* env, jobject self, jstring name) {
  const JNINativeInterface* f = env->functions;
  const char* utf = f->GetStringUTFChars(env, name, nullptr);
  jclass sbc = f->FindClass(env, "java/lang/StringBuilder");
  jmethodID ctor = f->GetMethodID(env, sbc, "<init>", "(Ljava/lang/String;)V");
  jobject sb = f->NewObject(env, sbc, ctor, f->NewStringUTF(env, "Bonjour "));
  jmethodID append_s = f->GetMethodID(env, sbc, "append", "(Ljava/lang/String;)Ljava/lang/StringBuilder;");
  jmethodID append_i = f->GetMethodID(env, sbc, "append", "(I)Ljava/lang/StringBuilder;");
  f->CallObjectMethod(env, sb, append_s, f->NewStringUTF(env, utf));  // MUTF-8 round trip
  f->CallObjectMethod(env, sb, append_s, f->NewStringUTF(env, " "));
  jclass self_class = f->GetObjectClass(env, self);
  jmethodID twice = f->GetStaticMethodID(env, self_class, "twice", "(I)I");
  jint t = f->CallStaticIntMethod(env, self_class, twice, 21);  // variadic call
  f->CallObjectMethod(env, sb, append_i, t);
  jmethodID to_string = f->GetMethodID(env, sbc, "toString", "()Ljava/lang/String;");
  jstring result = static_cast<jstring>(f->CallObjectMethod(env, sb, to_string));
  f->ReleaseStringUTFChars(env, name, utf);
  return result;
}

JNI_ABI void native_fail(JNIEnv* env, jclass) {
  jclass ise = env->functions->FindClass(env, "java/lang/IllegalStateException");
  env->functions->ThrowNew(env, ise, "depuis JNI");
}

JNI_ABI jint native_sum(JNIEnv* env, jclass, jintArray arr) {
  jsize n = env->functions->GetArrayLength(env, arr);
  jint* p = env->functions->GetIntArrayElements(env, arr, nullptr);
  jint s = 0;
  for (jsize i = 0; i < n; ++i) s += p[i];
  env->functions->ReleaseIntArrayElements(env, arr, p, JNI_ABORT);
  return s;
}

JNI_ABI jint native_bump(JNIEnv* env, jobject self) {
  const JNINativeInterface* f = env->functions;
  jclass cls = f->GetObjectClass(env, self);
  jfieldID fid = f->GetFieldID(env, cls, "counter", "I");
  jint v = f->GetIntField(env, self, fid) + 5;
  f->SetIntField(env, self, fid, v);
  return v;
}

JNI_ABI jint native_call_boom(JNIEnv* env, jclass cls) {
  const JNINativeInterface* f = env->functions;
  jmethodID boom = f->GetStaticMethodID(env, cls, "boom", "()V");
  f->CallStaticVoidMethod(env, cls, boom);
  if (f->ExceptionCheck(env)) {
    f->ExceptionClear(env);
    return 99;
  }
  return 0;
}

struct JniVm {
  std::unique_ptr<dex::DexFile> dex;
  bridge::NullHost host;
  std::unique_ptr<rt::Runtime> rt;
  std::unique_ptr<rt::Runtime::Scope> scope;
  JniVm() {
    dex = dex::DexFile::open(tool::write_dex({tool::assemble_smali(kJniTest, "jni.smali")}), "jni.dex");
    rt = std::make_unique<rt::Runtime>();
    bridge::install(rt->registry(), host);
    rt->add_dex(dex.get());
    scope = std::make_unique<rt::Runtime::Scope>(*rt, "test");
    JNIEnv* env = rt::jni_env(*rt);
    jclass cls = env->functions->FindClass(env, "JniTest");
    static const JNINativeMethod methods[] = {
        {"add", "(II)I", reinterpret_cast<void*>(native_add)},
        {"mix", "(IJFDIIIIDFJ)D", reinterpret_cast<void*>(native_mix)},
        {"greet", "(Ljava/lang/String;)Ljava/lang/String;", reinterpret_cast<void*>(native_greet)},
        {"fail", "()V", reinterpret_cast<void*>(native_fail)},
        {"sum", "([I)I", reinterpret_cast<void*>(native_sum)},
        {"bump", "()I", reinterpret_cast<void*>(native_bump)},
        {"callBoom", "()I", reinterpret_cast<void*>(native_call_boom)},
        {"critical", "(JIJFDIIIJI)J", reinterpret_cast<void*>(native_critical)},
        {"fast", "(JI)J", reinterpret_cast<void*>(native_fast)},
        {"markedWithReference", "([I)I", reinterpret_cast<void*>(native_sum)},
    };
    registered = env->functions->RegisterNatives(env, cls, methods, jint(std::size(methods)));
  }
  ~JniVm() {
    scope.reset();
    rt.reset();
  }
  jint registered = JNI_ERR;
  uint64_t call(const char* name, const char* sig, std::vector<uint32_t> args = {}) {
    return rt->call_static("LJniTest;", name, sig, std::move(args));
  }
};

std::vector<uint32_t> w64(uint64_t v) { return {uint32_t(v), uint32_t(v >> 32)}; }
uint32_t fbits(float f) {
  uint32_t b;
  std::memcpy(&b, &f, 4);
  return b;
}
uint64_t dbits(double d) {
  uint64_t b;
  std::memcpy(&b, &d, 8);
  return b;
}

}  // namespace

TEST(jni_register_and_call_natives) {
  JniVm vm;
  CHECK_EQ(vm.registered, JNI_OK);
  CHECK_EQ(int32_t(vm.call("add", "(II)I", {40, 2})), 42);
  CHECK_EQ(int32_t(vm.call("sumOf123", "()I")), 6);
}

TEST(jni_stack_arguments_and_floats) {
  JniVm vm;
  std::vector<uint32_t> args = {1};
  for (uint32_t x : w64(10000000000ull)) args.push_back(x);
  args.push_back(fbits(0.5f));
  for (uint32_t x : w64(dbits(0.25))) args.push_back(x);
  for (uint32_t x : {2u, 3u, 4u, 5u}) args.push_back(x);
  for (uint32_t x : w64(dbits(0.125))) args.push_back(x);
  args.push_back(fbits(0.0625f));
  for (uint32_t x : w64(6)) args.push_back(x);
  uint64_t r = vm.call("mix", "(IJFDIIIIDFJ)D", args);
  double d;
  std::memcpy(&d, &r, 8);
  CHECK(d == 10000000021.9375);
}

TEST(jni_critical_natives) {
  // android.annotation @CriticalNative: neither the JNIEnv nor the class; @FastNative: as any other.
  JniVm vm;
  CHECK_EQ(vm.registered, JNI_OK);
  std::vector<uint32_t> args;
  auto wide = [&](uint64_t v) { for (uint32_t x : w64(v)) args.push_back(x); };
  wide(10000000000ull);
  args.push_back(uint32_t(-2));
  wide(3);
  args.push_back(fbits(0.5f));
  wide(dbits(0.25));
  for (uint32_t x : {4u, 5u, 6u}) args.push_back(x);
  wide(20000000000ull);
  args.push_back(uint32_t(-7));
  for (int k = 0; k < 2; ++k) CHECK_EQ(int64_t(vm.call("critical", "(JIJFDIIIJI)J", args)), int64_t(29993654282));
  CHECK_EQ(int64_t(vm.call("fast", "(JI)J", {40, 0, 2})), int64_t(42));
  // Marked, but with an array: not a critical native.
  rt::Handle array = vm.rt->new_array("[I", 2);
  const int32_t values[2] = {30, 12};
  std::memcpy(vm.rt->array(array, "int[]").data.data(), values, sizeof values);
  CHECK_EQ(int32_t(vm.call("markedWithReference", "([I)I", {array})), 42);
}

TEST(jni_callbacks_strings_and_fields) {
  JniVm vm;
  rt::Class* cls = vm.rt->find_class("LJniTest;");
  rt::Handle obj = vm.rt->alloc(cls);
  uint32_t ctor_args[1] = {obj};
  vm.rt->invoke(cls->declared_method("<init>", "()V"), ctor_args, 1);
  rt::Handle name = vm.rt->new_string_utf8("Léo");
  uint64_t r = vm.rt->call_virtual(obj, "greet", "(Ljava/lang/String;)Ljava/lang/String;", {name});
  CHECK_EQ(vm.rt->string_utf8(rt::Handle(r)), std::string("Bonjour Léo 42"));
  CHECK_EQ(int32_t(vm.rt->call_virtual(obj, "bump", "()I")), 5);
  CHECK_EQ(int32_t(vm.rt->call_virtual(obj, "bump", "()I")), 10);
}

TEST(jni_exceptions_both_ways) {
  JniVm vm;
  CHECK_EQ(vm.rt->string_utf8(rt::Handle(vm.call("catchFail", "()Ljava/lang/String;"))), std::string("depuis JNI"));
  CHECK_EQ(int32_t(vm.call("callBoom", "()I")), 99);
  // A native method that was never registered fails explicitly.
  try {
    vm.call("unregistered", "()V");
    CHECK(false);
  } catch (const rt::JavaThrow& t) {
    CHECK_EQ(vm.rt->class_of(t.exception)->java_name(), std::string("java.lang.UnsatisfiedLinkError"));
  }
}

TEST(jni_references_and_vm) {
  JniVm vm;
  JNIEnv* env = rt::jni_env(*vm.rt);
  const JNINativeInterface* f = env->functions;
  CHECK_EQ(f->GetVersion(env), JNI_VERSION_1_6);
  jstring s = f->NewStringUTF(env, "global");
  jobject g = f->NewGlobalRef(env, s);
  CHECK_EQ(f->GetObjectRefType(env, g), JNIGlobalRefType);
  CHECK(f->IsSameObject(env, s, g));
  f->DeleteGlobalRef(env, g);
  JavaVM* jvm = nullptr;
  CHECK_EQ(f->GetJavaVM(env, &jvm), JNI_OK);
  JNIEnv* again = nullptr;
  CHECK_EQ(jvm->functions->GetEnv(jvm, reinterpret_cast<void**>(&again), JNI_VERSION_1_6), JNI_OK);
  CHECK(again == env);
  // Missing members are reported as pending exceptions, not crashes.
  jclass cls = f->FindClass(env, "JniTest");
  CHECK(f->GetMethodID(env, cls, "absente", "()V") == nullptr);
  CHECK(f->ExceptionCheck(env));
  f->ExceptionClear(env);
  CHECK(f->FindClass(env, "does/not/Exist") == nullptr);
  CHECK(f->ExceptionCheck(env));
  f->ExceptionClear(env);
}

namespace {

// A JNI_OnLoad that waits, without JNI, for a thread it starts: that thread needs the VM. Two
// seconds at most, for the test to end if the VM stays locked; the test joins the thread.
std::thread worker;
std::atomic<bool> called{false};
[[gnu::noinline]] bool thread_calls_vm(JavaVM* jvm) noexcept {
  called = false;
  worker = std::thread([jvm] {
    JNIEnv* env = nullptr;
    if (jvm->functions->AttachCurrentThread(jvm, &env, nullptr) != JNI_OK) return;
    if (env->functions->FindClass(env, "java/lang/String")) called = true;
    jvm->functions->DetachCurrentThread(jvm);
  });
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (!called && std::chrono::steady_clock::now() < end) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  return called;
}

JNI_ABI jint waiting_on_load(JavaVM* jvm, void*) {
  if (!thread_calls_vm(jvm)) return JNI_ERR;
  JNIEnv* env = nullptr;
  jvm->functions->GetEnv(jvm, reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
  native_fail(env, nullptr);  // an exception left pending
  return JNI_VERSION_1_6;
}

// FindClass from a native: the class of the loader of the code calling it (the native's
// class), as ART's FindClass uses the caller's class loader (Runtime::load_class).
JNI_ABI jint native_which(JNIEnv* env, jclass) {
  const JNINativeInterface* f = env->functions;
  jclass lib = f->FindClass(env, "Lib");
  if (!lib) return -1;
  jmethodID v = f->GetStaticMethodID(env, lib, "v", "()I");
  return v ? f->CallStaticIntMethod(env, lib, v) : -2;
}


}  // namespace

TEST(jni_on_load_runs_without_the_vm_lock) {
  JniVm vm;
  const size_t locals = vm.rt->current_thread()->jni_locals.size();
  const jint version = rt::call_on_load(*vm.rt, reinterpret_cast<void*>(waiting_on_load));
  vm.rt->run_blocking([] { worker.join(); });
  CHECK_EQ(version, JNI_VERSION_1_6);
  CHECK_EQ(vm.rt->current_thread()->jni_locals.size(), locals);
  try {
    rt::throw_pending(*vm.rt);
    CHECK(false);
  } catch (const rt::JavaThrow& t) {
    CHECK_EQ(vm.rt->class_of(t.exception)->java_name(), std::string("java.lang.IllegalStateException"));
  }
  rt::throw_pending(*vm.rt);  // once
  CHECK_EQ(int32_t(vm.call("add", "(II)I", {40, 2})), 42);
}

TEST(jni_find_class_uses_the_caller_loader) {
  const char* caller_a = R"SMALI(
.class public LCallerA;
.super Ljava/lang/Object;
.method public static native which()I
.end method
)SMALI";
  const char* caller_b = R"SMALI(
.class public LCallerB;
.super Ljava/lang/Object;
.method public static native which()I
.end method
)SMALI";
  auto lib = [](int v) {
    return std::string(".class public LLib;\n.super Ljava/lang/Object;\n.method public static v()I\n    .registers 1\n"
                       "    const/4 v0, ") + std::to_string(v) + "\n    return v0\n.end method\n";
  };
  auto one = dex::DexFile::open(tool::write_dex({tool::assemble_smali(lib(1).c_str(), "a.smali"),
                                                 tool::assemble_smali(caller_a, "a.smali")}), "a.dex");
  auto two = dex::DexFile::open(tool::write_dex({tool::assemble_smali(lib(2).c_str(), "b.smali"),
                                                 tool::assemble_smali(caller_b, "b.smali")}), "b.dex");
  bridge::NullHost host;
  rt::Runtime rt;
  bridge::install(rt.registry(), host);
  rt.add_dex(one.get());
  rt.add_dex(two.get());
  rt::Runtime::Scope scope(rt, "test");
  rt::Handle loader_a = rt.new_string_utf8("loader A"), loader_b = rt.new_string_utf8("loader B");
  rt::GlobalRef keep_a(rt, loader_a), keep_b(rt, loader_b);
  rt.find_dex_cache(one.get())->loader = loader_a;
  rt.find_dex_cache(two.get())->loader = loader_b;
  // Bound as RegisterNatives binds them (Method::jni_fn).
  for (auto [loader, name] : {std::pair{loader_a, "LCallerA;"}, std::pair{loader_b, "LCallerB;"}}) {
    rt::Class* c = rt.lookup_for_loader(loader, name);
    CHECK(c != nullptr);
    c->declared_method("which", "()I")->jni_fn = reinterpret_cast<void*>(native_which);
  }
  auto call = [&](rt::Handle loader, const char* name) {
    rt::Class* c = rt.lookup_for_loader(loader, name);
    return int32_t(rt.invoke(c->declared_method("which", "()I"), nullptr, 0));
  };
  CHECK_EQ(call(loader_a, "LCallerA;"), 1);
  CHECK_EQ(call(loader_b, "LCallerB;"), 2);
}
