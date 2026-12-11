/* AnyAndroid: the part of liblog's <log/log.h> conscrypt uses (ALOG with LOG_ERROR, LOG_INFO,
   LOG_VERBOSE), written to stderr as logcat shows it ("E/NativeCrypto: ..."). */
#pragma once
#include <stdio.h>
#define AA_CONSCRYPT_LOG_LOG_ERROR 'E'
#define AA_CONSCRYPT_LOG_LOG_INFO 'I'
#define AA_CONSCRYPT_LOG_LOG_VERBOSE 'V'
#define AA_CONSCRYPT_LOG_LOG_WARN 'W'
#define AA_CONSCRYPT_LOG_LOG_DEBUG 'D'
#define ALOG(priority, tag, ...)                                                   \
  (fprintf(stderr, "%c/%s: ", AA_CONSCRYPT_LOG_##priority, tag), fprintf(stderr, __VA_ARGS__), \
   fputc('\n', stderr))
#ifndef LOG_NDEBUG
#define LOG_NDEBUG 1
#endif
