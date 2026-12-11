/* AnyAndroid: the runtime calls JNI natives with the System V convention (that of Android's ELF
   libraries, JNI_ABI); conscrypt compiled into AnyAndroid uses Windows' convention. Each native
   registered through CONSCRYPT_NATIVE_METHOD goes through AaJniTrampoline<&f>::call, a JNI_ABI
   function with f's signature that calls f (the build replaces the macro's function pointer by
   it in a generated copy of native_crypto.cc). */
#pragma once
/* MinGW's corecrt.h defines ssize_t (__int64) unless _SSIZE_T_DEFINED; conscrypt's compat.h
   defines it for MSVC (typedef long ssize_t), which is then the only one of its sources. */
#define _SSIZE_T_DEFINED
#ifdef __cplusplus
#include "dex-engine/jni.h"
template <auto F>
struct AaJniTrampoline;
template <typename R, typename... Args, R (*F)(Args...)>
struct AaJniTrampoline<F> {
  static JNI_ABI R call(Args... args) { return F(args...); }
};
// The Windows socket behind a runtime descriptor (framework-bridge/libcore_net.cpp), -1 when the
// descriptor is not an open socket: what conscrypt's jniGetFDFromFileDescriptor returns.
extern "C" int aa_conscrypt_socket(int fd);

#endif
