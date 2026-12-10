/* AnyAndroid: the cflag "-DOSCL_UNUSED_ARG(x)=(void)(x)" of AOSP's Android.bp, which CMake cannot
   pass on the command line (function-style), included before each source instead. */
#ifndef AA_MP3DEC_DEFINES_H
#define AA_MP3DEC_DEFINES_H
#define OSCL_UNUSED_ARG(x) (void)(x)
#endif
