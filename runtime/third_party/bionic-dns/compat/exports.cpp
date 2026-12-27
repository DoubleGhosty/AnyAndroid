// The functions of this directory that libc.so exports (libc.map.txt), as the application calls them (System V),
// for runtime/bionic/resolver.cpp. Written for AnyAndroid.
#include "aa_host.h"

#include <arpa/nameser.h>
#include <netdb.h>
#include <resolv.h>

#include "resolv_netid.h"
#include "resolv_params.h"
#include "resolv_private.h"
#include "resolv_stats.h"

#include "exports.h"

// The application's own, as on Android LP64.
static_assert(sizeof(struct __res_state) == 9448 && offsetof(struct __res_state, options) == 16);
static_assert(offsetof(struct __res_state, sort_list) == 420 && offsetof(struct __res_state, _vcsock) == 528);
static_assert(sizeof(ns_msg) == 80 && sizeof(ns_rr) == 1048 && sizeof(HEADER) == 12);

namespace {

template <auto F>
struct SystemV;
template <class R, class... A, R (*F)(A...)>
struct SystemV<F> {
  static R __attribute__((sysv_abi)) call(A... args) { return F(args...); }
};

}  // namespace

#define E(name) {#name, reinterpret_cast<void*>(&SystemV<&name>::call)},
// 64-bit Android exports the functions of arpa/nameser.h under their own names (libc.map.txt).
#define N(name) {#name, reinterpret_cast<void*>(&SystemV<&__##name>::call)},
extern "C" const struct aa_dns_export aa_dns_exports[] = {
  E(__b64_ntop) E(__b64_pton) E(__dn_comp) E(__dn_count_labels) E(__dn_skipname) E(__fp_nquery) E(__fp_query)
  E(__get_h_errno) E(__hostalias) E(__loc_aton) E(__loc_ntoa) N(ns_format_ttl) N(ns_get16) N(ns_get32)
  N(ns_initparse) N(ns_makecanon) N(ns_msg_getflag) N(ns_name_compress) N(ns_name_ntol)
  N(ns_name_ntop) N(ns_name_pack) N(ns_name_pton) N(ns_name_rollback) N(ns_name_skip)
  N(ns_name_uncompress) N(ns_name_unpack) N(ns_parserr) N(ns_put16) N(ns_put32) N(ns_samename)
  N(ns_skiprr) N(ns_sprintrr) N(ns_sprintrrf) E(__p_cdname) E(__p_cdnname) E(__p_class) E(__p_fqname)
  E(__p_fqnname) E(__p_option) E(__p_query) E(__p_rcode) E(__p_secstodate) E(__p_time) E(__p_type) E(__putlong)
  E(__putshort) E(__res_close) E(__res_dnok) E(__res_hnok) E(__res_hostalias) E(__res_isourserver) E(__res_mailok)
  E(__res_nameinquery) E(__res_nclose) E(__res_ninit) E(__res_nmkquery) E(__res_nquery) E(__res_nquerydomain)
  E(__res_nsearch) E(__res_nsend) E(__res_ownok) E(__res_queriesmatch) E(__res_querydomain) E(__res_randomid)
  E(__res_send) E(__res_send_setqhook) E(__res_send_setrhook) E(__sym_ntop) E(__sym_ntos) E(__sym_ston) E(_getlong) E(_getshort) E(_resolv_delete_cache_for_net)
  E(_resolv_flush_cache_for_net) E(_resolv_set_nameservers_for_net) E(android_net_res_stats_aggregate)
  E(android_net_res_stats_get_info_for_net) E(android_net_res_stats_get_usable_servers) E(dn_expand) E(endservent)
  E(getservbyname) E(getservbyport) E(getservent) E(herror) E(hstrerror) E(inet_nsap_addr) E(inet_nsap_ntoa)
  E(res_init) E(res_mkquery) E(res_query) E(res_search) E(setservent)
    {"__p_class_syms", const_cast<struct res_sym*>(__p_class_syms)},
    {"__p_type_syms", const_cast<struct res_sym*>(__p_type_syms)},
    {nullptr, nullptr},
};
