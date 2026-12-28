# bionic's DNS resolver (libc/dns, android-17.0.0_r1; ISC and BSD licences: see NOTICE), the services table of
# getservbyname and what they use of OpenBSD, for runtime/bionic/resolver.cpp.
#
# compat/ is AnyAndroid's: Linux's and bionic's headers for these sources on MinGW, included first
# (aa_host.h), and the table of the functions libc.so exports (exports.cpp).
# Third-party code: built without the project's warning flags (and -Werror).
add_library(aa_dns STATIC
  compat/exports.cpp
  nameser/ns_name.c
  nameser/ns_netint.c
  nameser/ns_parse.c
  nameser/ns_print.c
  nameser/ns_samedomain.c
  nameser/ns_ttl.c
  resolv/herror.c
  resolv/res_cache.c
  resolv/res_comp.c
  resolv/res_data.cpp
  resolv/res_debug.c
  resolv/res_init.c
  resolv/res_mkquery.c
  resolv/res_query.c
  resolv/res_send.c
  resolv/res_state.c
  resolv/res_stats.c
  net/getservent.c
  isc/ev_streams.c
  isc/ev_timers.c
  isc/nsap_addr.c
  openbsd/base64.c
  openbsd/res_random.c)
target_compile_definitions(aa_dns PRIVATE ANDROID_CHANGES INET6)
# -mno-ms-bitfields: the structures the application gives (struct __res_state) are laid out as on Linux.
# -ftrivial-auto-var-init=zero: Android's default (build/soong, cc/config/global.go), which res_nsend relies on: for a
# network without a cache it reads the parameters and statistics that nobody filled, among them the time to wait.
target_compile_options(aa_dns PRIVATE -w -mno-ms-bitfields -ftrivial-auto-var-init=zero "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/compat/aa_host.h")
target_include_directories(aa_dns PRIVATE compat include include/arpa isc resolv nameser)
set_target_properties(aa_dns PROPERTIES
  C_STANDARD 99
  C_STANDARD_REQUIRED ON
  C_EXTENSIONS ON)
