/* AnyAndroid: the part of liblog's <log/log.h> Tremolo uses (ALOGE), written to stderr as logcat
   would show it, with Tremolo's tag "Tremolo" (LOG_TAG unset: liblog's default is none). */
#ifndef AA_TREMOLO_LOG_H
#define AA_TREMOLO_LOG_H
#include <stdio.h>
#define ALOGE(...) (fprintf(stderr, "E/Tremolo: "), fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))
#endif
