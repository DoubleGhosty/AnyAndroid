/* AnyAndroid: the Cygwin <_G_config.h> types Tremolo's os_types.h expects with GCC on _WIN32
   (MinGW has no such header): fixed-width integers; plus ogg_uint8_t, which the Android branch
   of os_types.h gets from config_types.h and the _WIN32 branch lacks. */
#ifndef AA_TREMOLO_G_CONFIG_H
#define AA_TREMOLO_G_CONFIG_H
#include <stdint.h>
typedef int64_t _G_int64_t;
typedef int32_t _G_int32_t;
typedef uint32_t _G_uint32_t;
typedef int16_t _G_int16_t;
typedef uint16_t _G_uint16_t;
typedef uint8_t ogg_uint8_t;
#endif
