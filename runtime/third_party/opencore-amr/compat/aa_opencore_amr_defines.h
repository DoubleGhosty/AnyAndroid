/* AnyAndroid: the cflags of AOSP's Android.bp files ("-DOSCL_UNUSED_ARG(x)=(void)(x)", which CMake cannot pass on
   the command line since it is function-style, and the two empty ones), included before each source instead. */
#ifndef AA_OPENCORE_AMR_DEFINES_H
#define AA_OPENCORE_AMR_DEFINES_H
#define OSCL_EXPORT_REF
#define OSCL_IMPORT_REF
#define OSCL_UNUSED_ARG(x) (void)(x)
#endif
