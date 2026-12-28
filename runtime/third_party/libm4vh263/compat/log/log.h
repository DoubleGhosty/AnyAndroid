/* AnyAndroid: what the decoder uses of liblog's <log/log.h>. Its few messages say why it refuses a stream or
   note a hole that was closed; the refusal itself reaches the application. */
#ifndef AA_M4VH263_LOG_H
#define AA_M4VH263_LOG_H
#define ALOGE(...) ((void)0)
#define android_errorWriteLog(tag, subtag) ((void)0)
#endif
