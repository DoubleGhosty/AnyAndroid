// pwd.h and grp.h: the users and groups of Android are numbers fixed when it is built (the AID_*
// of android_filesystem_config.h) and names made from them (u0_a12), after bionic's grp_pwd.cpp
// (android-17.0.0_r1). The files a manufacturer may add (/vendor/etc/passwd...) are not read: those
// of the image are empty. The same database answers the libcore (users.h).

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>

#include "bionic/internal.h"
#include "bionic/users.h"

namespace aa::bionic {

namespace {

struct AndroidId {
  const char* name;
  uint32_t aid;
};

// android_ids of bionic, as fs_config_generator.py makes it from
// android_filesystem_config.h (android-17.0.0_r1): AID_FOO is "foo".
constexpr AndroidId kAndroidIds[] = {
    {"root", 0}, {"daemon", 1}, {"bin", 2}, {"sys", 3}, {"system", 1000}, {"radio", 1001}, {"bluetooth", 1002},
    {"graphics", 1003}, {"input", 1004}, {"audio", 1005}, {"camera", 1006}, {"log", 1007}, {"compass", 1008},
    {"mount", 1009}, {"wifi", 1010}, {"adb", 1011}, {"install", 1012}, {"media", 1013}, {"dhcp", 1014},
    {"sdcard_rw", 1015}, {"vpn", 1016}, {"keystore", 1017}, {"usb", 1018}, {"drm", 1019}, {"mdnsr", 1020},
    {"gps", 1021}, {"media_rw", 1023}, {"mtp", 1024}, {"drmrpc", 1026}, {"nfc", 1027}, {"sdcard_r", 1028},
    {"clat", 1029}, {"loop_radio", 1030}, {"media_drm", 1031}, {"package_info", 1032}, {"sdcard_pics", 1033},
    {"sdcard_av", 1034}, {"sdcard_all", 1035}, {"logd", 1036}, {"shared_relro", 1037}, {"dbus", 1038},
    {"tlsdate", 1039}, {"media_ex", 1040}, {"audioserver", 1041}, {"metrics_coll", 1042}, {"metricsd", 1043},
    {"webserv", 1044}, {"debuggerd", 1045}, {"media_codec", 1046}, {"cameraserver", 1047}, {"firewall", 1048},
    {"trunks", 1049}, {"nvram", 1050}, {"dns", 1051}, {"dns_tether", 1052}, {"webview_zygote", 1053},
    {"vehicle_network", 1054}, {"media_audio", 1055}, {"media_video", 1056}, {"media_image", 1057},
    {"tombstoned", 1058}, {"media_obb", 1059}, {"ese", 1060}, {"ota_update", 1061}, {"automotive_evs", 1062},
    {"lowpan", 1063}, {"hsm", 1064}, {"reserved_disk", 1065}, {"statsd", 1066}, {"incidentd", 1067},
    {"secure_element", 1068}, {"lmkd", 1069}, {"llkd", 1070}, {"iorapd", 1071}, {"gpu_service", 1072},
    {"network_stack", 1073}, {"gsid", 1074}, {"fsverity_cert", 1075}, {"credstore", 1076},
    {"external_storage", 1077}, {"ext_data_rw", 1078}, {"ext_obb_rw", 1079}, {"context_hub", 1080},
    {"virtualizationservice", 1081}, {"artd", 1082}, {"uwb", 1083}, {"thread_network", 1084}, {"diced", 1085},
    {"dmesgd", 1086}, {"jc_weaver", 1087}, {"jc_strongbox", 1088}, {"jc_identitycred", 1089},
    {"sdk_sandbox", 1090}, {"security_log_writer", 1091}, {"prng_seeder", 1092}, {"uprobestats", 1093},
    {"cros_ec", 1094}, {"mmd", 1095}, {"update_engine_log", 1096}, {"ap_firmware", 1097}, {"pmgd", 1098},
    {"sdv_sd_agent", 1099}, {"sdv_dt_agent", 1100}, {"sdv_rpc_agent", 1101}, {"sdv_init_open_dice", 1102},
    {"shell", 2000}, {"cache", 2001}, {"diag", 2002}, {"net_bt_admin", 3001}, {"net_bt", 3002}, {"inet", 3003},
    {"net_raw", 3004}, {"net_admin", 3005}, {"net_bw_stats", 3006}, {"net_bw_acct", 3007}, {"readproc", 3009},
    {"wakelock", 3010}, {"uhid", 3011}, {"readtracefs", 3012}, {"virtualmachine", 3013}, {"everybody", 9997},
    {"misc", 9998}, {"nobody", 9999}, {"overflowuid", 65534},
};

constexpr uint32_t kAidAppStart = 10000, kAidAppEnd = 19999, kAidIsolatedStart = 90000, kAidIsolatedEnd = 99999,
                   kAidUserOffset = 100000, kAidOverflowUid = 65534, kAidCacheGidStart = 20000, kAidCacheGidEnd = 29999,
                   kAidExtGidStart = 30000, kAidExtGidEnd = 39999, kAidExtCacheGidStart = 40000,
                   kAidExtCacheGidEnd = 49999, kAidSharedGidStart = 50000, kAidSharedGidEnd = 59999;

const AndroidId* android_id(uint32_t aid) {
  for (const auto& id : kAndroidIds) {
    if (id.aid == aid) return &id;
  }
  return nullptr;
}

const AndroidId* android_id(std::string_view name) {
  for (const auto& id : kAndroidIds) {
    if (name == id.name) return &id;
  }
  return nullptr;
}

// Platform AIDs valid in secondary users (PackageManagerService's shared users).
bool secondary_user_allowed(uint32_t aid) {
  for (const char* name : {"system", "radio", "log", "nfc", "bluetooth", "shell", "secure_element", "network_stack"}) {
    const AndroidId* id = android_id(name);
    if (id && id->aid == aid) return true;
  }
  return false;
}

// is_valid_app_id: a platform id allowed in secondary users, or an id of the
// reserved ranges (users: applications, isolated; groups also the cache,
// external and shared ranges, the shared one for user 0 only).
bool valid_app_id(uint32_t id, bool is_group) {
  uint32_t appid = id % kAidUserOffset;
  if (appid == kAidOverflowUid) return false;
  if (appid < kAidAppStart && secondary_user_allowed(appid)) return true;
  if (appid >= kAidSharedGidStart && appid <= kAidSharedGidEnd && appid != id) return false;
  auto in = [appid](uint32_t start, uint32_t end) { return appid >= start && appid <= end; };
  if (in(kAidAppStart, kAidAppEnd) || in(kAidIsolatedStart, kAidIsolatedEnd)) return true;
  return is_group && (in(kAidCacheGidStart, kAidCacheGidEnd) || in(kAidExtGidStart, kAidExtGidEnd) ||
                      in(kAidExtCacheGidStart, kAidExtCacheGidEnd) || in(kAidSharedGidStart, kAidSharedGidEnd));
}

// app_id_to_passwd: u0_a12, u0_i3, u10_system...
std::optional<User> application_user(uint32_t uid) {
  if (uid < kAidAppStart || !valid_app_id(uid, false)) return std::nullopt;
  uint32_t appid = uid % kAidUserOffset, user = uid / kAidUserOffset;
  User p;
  if (appid >= kAidIsolatedStart) {
    p.name = "u" + std::to_string(user) + "_i" + std::to_string(appid - kAidIsolatedStart);
  } else if (appid < kAidAppStart) {
    if (const AndroidId* id = android_id(appid)) p.name = "u" + std::to_string(user) + "_" + id->name;
  } else {
    p.name = "u" + std::to_string(user) + "_a" + std::to_string(appid - kAidAppStart);
  }
  p.dir = appid < kAidAppStart ? "/" : "/data";
  p.shell = "/bin/sh";
  p.uid = uid;
  return p;
}

bool oem_id(uint32_t id) { return (id >= 2900 && id <= 2999) || (id >= 5000 && id <= 5999); }

// app_id_from_name: u<user>_a<n>, u<user>_i<n>, u<user>_<platform id>, and
// for groups all_a<n>, u<user>_a<n>_cache, _ext and _ext_cache; 0 if none.
uint32_t app_id_from_name(const std::string& name, bool is_group = false) {
  char* end = nullptr;
  unsigned long user = 0;
  bool shared = false;
  if (is_group && name.compare(0, 3, "all") == 0) {
    end = const_cast<char*>(name.c_str() + 3);
    shared = true;
  } else if (name.size() >= 2 && name[0] == 'u' && std::isdigit(static_cast<unsigned char>(name[1]))) {
    user = std::strtoul(name.c_str() + 1, &end, 10);
  } else {
    return 0;
  }
  if (end[0] != '_' || end[1] == 0) return 0;
  unsigned long appid = 0;
  if (end[1] == 'a' && std::isdigit(static_cast<unsigned char>(end[2]))) {
    appid = std::strtoul(end + 2, &end, 10);
    if (shared) {
      appid += kAidSharedGidStart;
      if (appid > kAidSharedGidEnd) return 0;
    } else if (is_group && std::strcmp(end, "_ext_cache") == 0) {
      end += 10;
      appid += kAidExtCacheGidStart;
    } else if (is_group && std::strcmp(end, "_ext") == 0) {
      end += 4;
      appid += kAidExtGidStart;
    } else if (is_group && std::strcmp(end, "_cache") == 0) {
      end += 6;
      appid += kAidCacheGidStart;
    } else {
      appid += kAidAppStart;
    }
  } else if (end[1] == 'i' && std::isdigit(static_cast<unsigned char>(end[2]))) {
    appid = std::strtoul(end + 2, &end, 10) + kAidIsolatedStart;
  } else if (const AndroidId* id = android_id(std::string_view(end + 1))) {
    appid = id->aid;
    end += std::strlen(id->name) + 1;
    if (!secondary_user_allowed(uint32_t(appid))) return 0;
  }
  if (end[0] != 0 || user > 1000 || appid >= kAidUserOffset) return 0;
  return uint32_t(appid + user * kAidUserOffset);
}

// print_app_name_from_gid.
std::string app_group_name(uint32_t gid) {
  uint32_t appid = gid % kAidUserOffset, user = gid / kAidUserOffset;
  std::string u = "u" + std::to_string(user);
  if (appid >= kAidIsolatedStart) return u + "_i" + std::to_string(appid - kAidIsolatedStart);
  if (user == 0 && appid >= kAidSharedGidStart && appid <= kAidSharedGidEnd) return "all_a" + std::to_string(appid - kAidSharedGidStart);
  if (appid >= kAidExtCacheGidStart && appid <= kAidExtCacheGidEnd) return u + "_a" + std::to_string(appid - kAidExtCacheGidStart) + "_ext_cache";
  if (appid >= kAidExtGidStart && appid <= kAidExtGidEnd) return u + "_a" + std::to_string(appid - kAidExtGidStart) + "_ext";
  if (appid >= kAidCacheGidStart && appid <= kAidCacheGidEnd) return u + "_a" + std::to_string(appid - kAidCacheGidStart) + "_cache";
  if (appid < kAidAppStart) {
    const AndroidId* id = android_id(appid);
    return id ? u + "_" + id->name : std::string();
  }
  return u + "_a" + std::to_string(appid - kAidAppStart);
}

}  // namespace

// getpwuid_internal: the AID table, the OEM ranges, then the applications'.
std::optional<User> user_by_id(uint32_t uid) {
  if (const AndroidId* id = android_id(uid)) return User{id->name, "/", "/bin/sh", uid};
  if (oem_id(uid)) return User{"oem_" + std::to_string(uid), "/", "/bin/sh", uid};
  return application_user(uid);
}
std::optional<User> user_by_name(const std::string& name) {
  if (const AndroidId* id = android_id(std::string_view(name))) return User{id->name, "/", "/bin/sh", id->aid};
  unsigned oem = 0;
  if (std::sscanf(name.c_str(), "oem_%u", &oem) == 1 && oem_id(oem)) return user_by_id(oem);
  return application_user(app_id_from_name(name));
}

// getgrgid_internal: the AID table, the OEM ranges, then the applications' groups.
std::optional<std::string> group_name(uint32_t gid) {
  if (const AndroidId* id = android_id(gid)) return std::string(id->name);
  if (oem_id(gid)) return "oem_" + std::to_string(gid);
  if (gid < kAidAppStart || !valid_app_id(gid, true)) return std::nullopt;
  std::string name = app_group_name(gid);
  if (name.empty()) return std::nullopt;
  return name;
}
std::optional<uint32_t> group_id(const std::string& name) {
  if (const AndroidId* id = android_id(std::string_view(name))) return id->aid;
  unsigned oem = 0;
  if (std::sscanf(name.c_str(), "oem_%u", &oem) == 1 && oem_id(oem)) return uint32_t(oem);
  uint32_t gid = app_id_from_name(name, true);
  if (gid < kAidAppStart || !valid_app_id(gid, true)) return std::nullopt;
  return gid;
}

namespace {

// --- pwd.h, grp.h ------------------------------------------------------------------------------------

constexpr size_t kText = 32;  // kGrpPwdBufferSize: longer names are cut
struct LinuxPasswd {
  char *name, *password;
  uint32_t uid, gid;
  char *gecos, *dir, *shell;
};
static_assert(sizeof(LinuxPasswd) == 48);
struct LinuxGroup {
  char *name, *password;
  uint32_t gid;
  char** members;
};
static_assert(sizeof(LinuxGroup) == 32);

// passwd_state_t and group_state_t: what a thread's last result points into, and what the caller's
// buffer of the _r functions must hold (ERANGE when it is smaller). `next`: getpwent's place.
struct UserState {
  LinuxPasswd entry;
  char name[kText], dir[kText], shell[kText];
  int64_t next;
};
static_assert(sizeof(UserState) == 152);
struct GroupState {
  LinuxGroup entry;
  char* members[2];
  char name[kText];
  int64_t next;
};
static_assert(sizeof(GroupState) == 88);

UserState& user_state() {
  thread_local UserState state{};
  return state;
}
GroupState& group_state() {
  thread_local GroupState state{};
  return state;
}

void copy(char (&to)[kText], const std::string& text) { std::snprintf(to, kText, "%s", text.c_str()); }
LinuxPasswd* fill(UserState& s, const std::optional<User>& user) {
  if (!user) return set_errno(kENOENT), nullptr;
  copy(s.name, user->name);
  copy(s.dir, user->dir);
  copy(s.shell, user->shell);
  s.entry = {s.name, nullptr, user->uid, user->uid, nullptr, s.dir, s.shell};
  return &s.entry;
}
LinuxGroup* fill(GroupState& s, const std::optional<std::string>& name, uint32_t gid) {
  if (!name) return set_errno(kENOENT), nullptr;
  copy(s.name, *name);
  s.members[0] = s.name;
  s.members[1] = nullptr;
  s.entry = {s.name, nullptr, gid, s.members};
  return &s.entry;
}
LinuxGroup* fill_named(GroupState& s, const char* name) {
  const std::optional<uint32_t> gid = group_id(name);
  return fill(s, gid ? group_name(*gid) : std::nullopt, gid.value_or(0));
}

LinuxPasswd* AA_SYSV bi_getpwuid(uint32_t uid) { return fill(user_state(), user_by_id(uid)); }
LinuxPasswd* AA_SYSV bi_getpwnam(const char* name) { return fill(user_state(), user_by_name(name)); }
LinuxGroup* AA_SYSV bi_getgrgid(uint32_t gid) { return fill(group_state(), group_name(gid), gid); }
LinuxGroup* AA_SYSV bi_getgrnam(const char* name) { return fill_named(group_state(), name); }

// The _r functions: the entry in `out`, its strings in `buf`; the error is returned (ENOENT for a
// name nobody has), errno untouched.
template <typename State, typename Entry, typename Find>
int into_buffer(Entry* out, char* buf, size_t size, Entry** result, Find find) {
  *result = nullptr;
  char* p = reinterpret_cast<char*>((reinterpret_cast<uintptr_t>(buf) + 7) & ~uintptr_t(7));
  if (p + sizeof(State) > buf + size) return kERANGE;
  auto* state = reinterpret_cast<State*>(p);
  std::memset(state, 0, sizeof *state);
  const int saved = error_number();
  Entry* found = find(*state);
  const int error = error_number();
  set_errno(saved);
  if (!found) return error;
  *out = *found;
  *result = out;
  return 0;
}
int AA_SYSV bi_getpwuid_r(uint32_t uid, LinuxPasswd* out, char* buf, size_t size, LinuxPasswd** result) {
  return into_buffer<UserState>(out, buf, size, result, [&](UserState& s) { return fill(s, user_by_id(uid)); });
}
int AA_SYSV bi_getpwnam_r(const char* name, LinuxPasswd* out, char* buf, size_t size, LinuxPasswd** result) {
  return into_buffer<UserState>(out, buf, size, result, [&](UserState& s) { return fill(s, user_by_name(name)); });
}
int AA_SYSV bi_getgrgid_r(uint32_t gid, LinuxGroup* out, char* buf, size_t size, LinuxGroup** result) {
  return into_buffer<GroupState>(out, buf, size, result, [&](GroupState& s) { return fill(s, group_name(gid), gid); });
}
int AA_SYSV bi_getgrnam_r(const char* name, LinuxGroup* out, char* buf, size_t size, LinuxGroup** result) {
  return into_buffer<GroupState>(out, buf, size, result, [&](GroupState& s) { return fill_named(s, name); });
}

// getpwent and getgrent: the AID table, the OEM ranges, then every application id of the first user
// (get_next_app_id), 20 000 users and more groups. The ids the partitions reserve (6000-7999) have
// no entry without their files. -1 once at the end, until setpwent.
struct IdRange {
  uint32_t start, end;
};
constexpr IdRange kUserRanges[] = {{kAidAppStart, kAidAppEnd}, {kAidIsolatedStart, kAidIsolatedEnd}};
constexpr IdRange kGroupRanges[] = {{kAidAppStart, kAidAppEnd},
                                    {kAidCacheGidStart, kAidCacheGidEnd},
                                    {kAidExtGidStart, kAidExtGidEnd},
                                    {kAidExtCacheGidStart, kAidExtCacheGidEnd},
                                    {kAidSharedGidStart, kAidSharedGidEnd},
                                    {kAidIsolatedStart, kAidIsolatedEnd}};
template <size_t N>
std::optional<uint32_t> next_id(int64_t& next, const IdRange (&ranges)[N]) {
  if (next < 0) return std::nullopt;
  int64_t at = next;
  if (at < int64_t(std::size(kAndroidIds))) return ++next, kAndroidIds[at].aid;
  at -= int64_t(std::size(kAndroidIds));
  if (at < 100) return ++next, uint32_t(2900 + at);
  at -= 100;
  if (at < 1000) return ++next, uint32_t(5000 + at);
  int64_t id = next < ranges[0].start ? ranges[0].start : next + 1;
  for (size_t i = 1; i < N; ++i) {
    if (id > ranges[i - 1].end && id < ranges[i].start) id = ranges[i].start;
  }
  if (id > ranges[N - 1].end) return next = -1, std::nullopt;
  next = id;
  return uint32_t(id);
}
LinuxPasswd* AA_SYSV bi_getpwent() {
  UserState& s = user_state();
  const std::optional<uint32_t> id = next_id(s.next, kUserRanges);
  return id ? fill(s, user_by_id(*id)) : nullptr;
}
LinuxGroup* AA_SYSV bi_getgrent() {
  GroupState& s = group_state();
  const std::optional<uint32_t> id = next_id(s.next, kGroupRanges);
  return id ? fill(s, group_name(*id), *id) : nullptr;
}
void AA_SYSV bi_setpwent() { user_state().next = 0; }
void AA_SYSV bi_setgrent() { group_state().next = 0; }

char* AA_SYSV bi_getlogin() {
  LinuxPasswd* user = bi_getpwuid(uint32_t(process().uid));
  return user ? user->name : nullptr;
}
int AA_SYSV bi_getlogin_r(char* buf, size_t size) {
  const char* name = bi_getlogin();
  if (!name) return error_number();
  const size_t n = std::strlen(name) + 1;
  if (n > size) return kERANGE;
  std::memcpy(buf, name, n);
  return 0;
}

}  // namespace

void add_users(Table& t) {
  t["getpwuid"] = addr(&bi_getpwuid);
  t["getpwnam"] = addr(&bi_getpwnam);
  t["getgrgid"] = addr(&bi_getgrgid);
  t["getgrnam"] = addr(&bi_getgrnam);
  t["getpwuid_r"] = addr(&bi_getpwuid_r);
  t["getpwnam_r"] = addr(&bi_getpwnam_r);
  t["getgrgid_r"] = addr(&bi_getgrgid_r);
  t["getgrnam_r"] = addr(&bi_getgrnam_r);
  t["getpwent"] = addr(&bi_getpwent);
  t["getgrent"] = addr(&bi_getgrent);
  t["setpwent"] = t["endpwent"] = addr(&bi_setpwent);
  t["setgrent"] = t["endgrent"] = addr(&bi_setgrent);
  t["getlogin"] = addr(&bi_getlogin);
  t["getlogin_r"] = addr(&bi_getlogin_r);
}

}  // namespace aa::bionic
