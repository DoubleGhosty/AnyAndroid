# Conscrypt's JNI (external/conscrypt common/src/jni, android-17.0.0_r1; Apache 2.0: see LICENSE
# and NOTICE), built as Android's libjavacrypto (Android.bp): every source, JNI_JARJAR_PREFIX
# com/android/, ANDROID defined as on the device (FileDescriptor.descriptor...), on BoringSSL
# (runtime/third_party/boringssl) and libnativehelper's header-only part (nativehelper/,
# platform/libnativehelper android-17.0.0_r1). The bridge calls its libconscrypt_JNI_OnLoad when
# NativeCrypto loads "javacrypto".
#
# compat/: <jni.h> (the runtime's JNI), liblog's <log/log.h> and <android/log.h>, and
# aa_jni_trampoline.h. The sources in src/ are unmodified; jniutil.cc and native_crypto.cc are
# compiled from copies generated here (aa_conscrypt_patch), with these changes:
#  - jniGetFDFromFileDescriptor maps the runtime's descriptor to its Windows socket
#    (aa_conscrypt_socket): ConscryptFileDescriptorSocket's SSL_set_fd, select and ioctlsocket.
#  - CONSCRYPT_NATIVE_METHOD registers AaJniTrampoline<&f>::call, a JNI_ABI (System V) function
#    calling f: the runtime calls natives with Android's convention, the compiled code uses
#    Windows' one.
#  - The system image's com.android.conscrypt APEX is a later mainline build than the
#    android-17.0.0_r1 tag: its NativeCrypto declares SSLHandshakeCallbacks
#    .serverCertificateRequested(int[] signatureAlgs) and no longer has the TLS Channel ID natives.
#    The callback receives the peer's signature algorithms as upstream conscrypt passes them
#    (google/conscrypt 220e4a26, SSL_get0_peer_verify_algorithms), and the three Channel ID
#    natives are not registered (RegisterNatives fails on a method the class does not declare).
# Third-party code: built without the project's warning flags (and -Werror).

# Copies src/`name` to the build directory with the text of each variable named FROM replaced by
# that of the variable named TO after it (names rather than texts: CMake would split those on
# their ';'); each FROM text must occur exactly once.
function(aa_conscrypt_patch name out)
  set(src ${CMAKE_CURRENT_SOURCE_DIR}/src/${name})
  file(READ ${src} text)
  set(pairs ${ARGN})
  list(LENGTH pairs n)
  math(EXPR last "${n} - 1")
  foreach(i RANGE 0 ${last} 2)
    math(EXPR j "${i} + 1")
    list(GET pairs ${i} from_var)
    list(GET pairs ${j} to_var)
    set(from "${${from_var}}")
    set(to "${${to_var}}")
    string(FIND "${text}" "${from}" first)
    string(FIND "${text}" "${from}" again REVERSE)
    if(first EQUAL -1 OR NOT first EQUAL again)
      message(FATAL_ERROR "conscrypt : le texte à remplacer de ${name} n'y figure pas une seule fois : ${from}")
    endif()
    string(REPLACE "${from}" "${to}" text "${text}")
  endforeach()
  set(gen ${CMAKE_CURRENT_BINARY_DIR}/${name})
  file(WRITE ${gen}.tmp "${text}")
  configure_file(${gen}.tmp ${gen} COPYONLY)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${src})
  set(${out} ${gen} PARENT_SCOPE)
endfunction()

set(register_from "reinterpret_cast<void*>(NativeCrypto_##functionName)}")
set(register_to "reinterpret_cast<void*>(&AaJniTrampoline<&NativeCrypto_##functionName>::call)}")
set(callback_from [=[
    JNI_TRACE("ssl=%p select_certificate_cb calling serverCertificateRequested", ssl);
    env->CallVoidMethod(sslHandshakeCallbacks, methodID);
]=])
set(callback_to [=[
    const uint16_t* sigalgs = nullptr;
    size_t sigalgs_num = SSL_get0_peer_verify_algorithms(ssl, &sigalgs);

    if (sigalgs_num > static_cast<size_t>(INT_MAX)) {
        conscrypt::jniutil::throwRuntimeException(env, "Too many signature algorithms");
        return ssl_select_cert_error;
    }
    jintArray signatureAlgs = env->NewIntArray(static_cast<jsize>(sigalgs_num));
    if (signatureAlgs == nullptr) {
        return ssl_select_cert_error;
    }
    {
        ScopedIntArrayRW sigAlgsRW(env, signatureAlgs);
        if (sigAlgsRW.get() == nullptr) {
            return ssl_select_cert_error;
        }
        for (size_t i = 0; i < sigalgs_num; i++) {
            sigAlgsRW[i] = sigalgs[i];
        }
    }

    JNI_TRACE("ssl=%p select_certificate_cb calling serverCertificateRequested", ssl);
    env->CallVoidMethod(sslHandshakeCallbacks, methodID, signatureAlgs);
]=])
set(channel_id_from [=[
        CONSCRYPT_NATIVE_METHOD(SSL_enable_tls_channel_id, "(J" REF_SSL ")V"),
        CONSCRYPT_NATIVE_METHOD(SSL_get_tls_channel_id, "(J" REF_SSL ")[B"),
        CONSCRYPT_NATIVE_METHOD(SSL_set1_tls_channel_id, "(J" REF_SSL REF_EVP_PKEY ")V"),
]=])
set(channel_id_to "")
aa_conscrypt_patch(native_crypto.cc native_crypto_gen
  register_from register_to
  callback_from callback_to
  channel_id_from channel_id_to)
set(callback_sig_from [=["serverCertificateRequested", "()V"]=])
set(callback_sig_to [=["serverCertificateRequested", "([I)V"]=])
# A FileDescriptor's descriptor is the runtime's (its Vfs); BoringSSL's socket BIO and netutil
# need the Windows socket behind it (aa_conscrypt_socket, libcore_net.cpp), -1 when none.
set(fd_from "        return env->GetIntField(fileDescriptor, fileDescriptor_fd);")
set(fd_to "        return aa_conscrypt_socket(env->GetIntField(fileDescriptor, fileDescriptor_fd));")
aa_conscrypt_patch(jniutil.cc jniutil_gen callback_sig_from callback_sig_to fd_from fd_to)

add_library(aa_conscrypt STATIC
  src/compatibility_close_monitor.cc
  src/jniload.cc
  src/netutil.cc
  ${jniutil_gen}
  ${native_crypto_gen})
target_compile_definitions(aa_conscrypt PRIVATE ANDROID JNI_JARJAR_PREFIX=com/android/ WIN32_LEAN_AND_MEAN
  NOMINMAX _WIN32_WINNT=0x0A00)
target_compile_options(aa_conscrypt PRIVATE -w -include ${CMAKE_CURRENT_SOURCE_DIR}/compat/aa_jni_trampoline.h)
target_include_directories(aa_conscrypt PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/compat
  ${CMAKE_CURRENT_SOURCE_DIR}/include
  ${CMAKE_CURRENT_SOURCE_DIR}/nativehelper
  ${PROJECT_SOURCE_DIR}/runtime)
target_link_libraries(aa_conscrypt PUBLIC aa_bssl_ssl aa_bssl_crypto ws2_32)
set_target_properties(aa_conscrypt PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
