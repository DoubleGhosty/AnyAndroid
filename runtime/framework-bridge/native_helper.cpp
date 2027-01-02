// libnativehelper.so as the NDK has it (libnativehelper.map.txt at android-17.0.0_r1, LIBNATIVEHELPER_S):
// - AFileDescriptor (file_descriptor_jni.c): the descriptor of a java.io.FileDescriptor;
// - the JNI Invocation API (JniInvocation.c, and art/runtime/jni/java_vm_ext.cc behind it): the process's one virtual machine.
#include <string_view>

#include "dex-engine/jni.h"
#include "framework-bridge/native_symbols.h"

namespace aa::bridge {

namespace {

constexpr const char* kTag = "file_descriptor_jni";

// JniConstants_FileDescriptorClass; a local reference.
jclass descriptor_class(JNIEnv* env) { return env->functions->FindClass(env, "java/io/FileDescriptor"); }

jclass class_of(JNIEnv* env, jobject instance) {
  if (!instance) native_fatal(kTag, "FileDescriptor is NULL");
  const jclass c = descriptor_class(env);
  if (!env->functions->IsInstanceOf(env, instance, c)) native_fatal(kTag, "Argument is not a FileDescriptor");
  return c;
}

jobject AA_SYSV AFileDescriptor_create(JNIEnv* env) {
  const JNINativeInterface* f = env->functions;
  const jclass c = descriptor_class(env);
  const jobject made = f->NewObjectA(env, c, f->GetMethodID(env, c, "<init>", "()V"), nullptr);
  f->DeleteLocalRef(env, c);
  return made;
}

int AA_SYSV AFileDescriptor_getFd(JNIEnv* env, jobject instance) {
  const JNINativeInterface* f = env->functions;
  const jclass c = class_of(env, instance);
  const int fd = f->GetIntField(env, instance, f->GetFieldID(env, c, "descriptor", "I"));
  f->DeleteLocalRef(env, c);
  return fd;
}

void AA_SYSV AFileDescriptor_setFd(JNIEnv* env, jobject instance, int fd) {
  const JNINativeInterface* f = env->functions;
  const jclass c = class_of(env, instance);
  jvalue argument{};
  argument.i = fd;
  f->CallVoidMethodA(env, instance, f->GetMethodID(env, c, "setInt$", "(I)V"), &argument);
  f->DeleteLocalRef(env, c);
}

jint AA_SYSV JNI_GetCreatedJavaVMs(JavaVM** vms, jsize size, jsize* count) {
  JavaVM* vm = nullptr;
  with_native_runtime([&](rt::Runtime& rt) { vm = rt::java_vm(rt); });
  *count = vm ? 1 : 0;
  if (vm && size > 0) vms[0] = vm;
  return JNI_OK;
}

// "We don't support this.", and no second machine in a process.
jint AA_SYSV JNI_GetDefaultJavaVMInitArgs(void*) { return JNI_ERR; }
jint AA_SYSV JNI_CreateJavaVM(JavaVM**, JNIEnv**, void*) { return JNI_ERR; }

}  // namespace

void* helper_symbol(std::string_view name) {
  static const NativeSymbols symbols{
      {"AFileDescriptor_create", native_address(&AFileDescriptor_create)},
      {"AFileDescriptor_getFd", native_address(&AFileDescriptor_getFd)},
      {"AFileDescriptor_setFd", native_address(&AFileDescriptor_setFd)},
      {"JNI_GetCreatedJavaVMs", native_address(&JNI_GetCreatedJavaVMs)},
      {"JNI_GetDefaultJavaVMInitArgs", native_address(&JNI_GetDefaultJavaVMInitArgs)},
      {"JNI_CreateJavaVM", native_address(&JNI_CreateJavaVM)},
  };
  return native_symbol(symbols, name);
}

}  // namespace aa::bridge
