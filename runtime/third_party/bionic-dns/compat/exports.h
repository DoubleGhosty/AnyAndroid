/* What libc.so exports of this directory (exports.cpp): functions called as the application calls them, and
 * two tables; ends with a null name. Written for AnyAndroid. */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
struct aa_dns_export {
  const char* name;
  void* address;
};
extern const struct aa_dns_export aa_dns_exports[];
#ifdef __cplusplus
}
#endif
