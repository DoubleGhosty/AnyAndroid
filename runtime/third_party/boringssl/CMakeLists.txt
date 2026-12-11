# BoringSSL, AOSP's copy (external/boringssl, android-17.0.0_r1, upstream revision in
# BORINGSSL_REVISION; licenses: see LICENSE and NOTICE), built as Android's system libcrypto and
# libssl (Android.bp): the crypto and ssl sources of android-sources.cmake (sources.cmake),
# OPENSSL_SMALL and BORINGSSL_ANDROID_SYSTEM as its cflags, statically, and the portable C code
# (OPENSSL_NO_ASM: no assembly for MinGW). Conscrypt's natives (framework-bridge) call it as
# libjavacrypto does.
#
# Third-party code: built without the project's warning flags (and -Werror).
include(${CMAKE_CURRENT_SOURCE_DIR}/sources.cmake)

add_library(aa_bssl_crypto STATIC ${AA_BSSL_CRYPTO_SOURCES})
add_library(aa_bssl_ssl STATIC ${AA_BSSL_SSL_SOURCES})
foreach(t aa_bssl_crypto aa_bssl_ssl)
  target_compile_definitions(${t}
    PUBLIC OPENSSL_NO_ASM OPENSSL_SMALL BORINGSSL_ANDROID_SYSTEM
    # windows.h without wincrypt.h (its X509_NAME and OCSP_* macros clash with BoringSSL's names).
    PRIVATE BORINGSSL_IMPLEMENTATION WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
  target_compile_options(${t} PRIVATE -w)
  target_include_directories(${t} SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/include)
  set_target_properties(${t} PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON C_STANDARD 11)
endforeach()
target_link_libraries(aa_bssl_ssl PUBLIC aa_bssl_crypto)
# rand: the system's generator (ProcessPrng in bcryptprimitives on Windows).
target_link_libraries(aa_bssl_crypto PUBLIC ws2_32 bcrypt)
