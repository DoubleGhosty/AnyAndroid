// pwd.h and grp.h (test_bionic.cpp, test_arm64.cpp), called as a library of the NDK calls them, on
// x86_64 and on arm64: the users and groups of Android by number, by name and one after the other.
// Expected results are bionic's (grp_pwd.cpp, android-17.0.0_r1). Each function returns 0, or the
// line of the first check that failed.
#include <stddef.h>
#include <stdint.h>

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
enum { EPERM = 1, ENOENT = 2, ERANGE = 34 };

extern int* __errno(void);
#define errno (*__errno())
extern int strcmp(const char*, const char*), strncmp(const char*, const char*, size_t);
extern unsigned getuid(void);
static int same(const char* a, const char* b) { return a && !strcmp(a, b); }

struct passwd { char *pw_name, *pw_passwd; unsigned pw_uid, pw_gid; char *pw_gecos, *pw_dir, *pw_shell; };
struct group { char *gr_name, *gr_passwd; unsigned gr_gid; char** gr_mem; };
extern struct passwd *getpwuid(unsigned), *getpwnam(const char*), *getpwent(void);
extern struct group *getgrgid(unsigned), *getgrnam(const char*), *getgrent(void);
extern int getpwuid_r(unsigned, struct passwd*, char*, size_t, struct passwd**), getpwnam_r(const char*, struct passwd*, char*, size_t, struct passwd**);
extern int getgrgid_r(unsigned, struct group*, char*, size_t, struct group**), getgrnam_r(const char*, struct group*, char*, size_t, struct group**);
extern void setpwent(void), endpwent(void), setgrent(void), endgrent(void);
extern char* getlogin(void);
extern int getlogin_r(char*, size_t);

static int is_user(const struct passwd* p, unsigned id, const char* name, const char* dir) {
  return p && p->pw_uid == id && p->pw_gid == id && same(p->pw_name, name) && !p->pw_passwd && !p->pw_gecos &&
         same(p->pw_dir, dir) && same(p->pw_shell, "/bin/sh");
}

int users(void) {
  CHECK(is_user(getpwuid(0), 0, "root", "/"));
  CHECK(is_user(getpwuid(1000), 1000, "system", "/"));
  CHECK(is_user(getpwnam("shell"), 2000, "shell", "/"));
  CHECK(is_user(getpwuid(2950), 2950, "oem_2950", "/"));
  CHECK(is_user(getpwnam("oem_5001"), 5001, "oem_5001", "/"));
  CHECK(is_user(getpwuid(10012), 10012, "u0_a12", "/data"));
  CHECK(is_user(getpwnam("u0_a12"), 10012, "u0_a12", "/data"));
  CHECK(is_user(getpwuid(1010003), 1010003, "u10_a3", "/data"));
  CHECK(is_user(getpwnam("u10_a3"), 1010003, "u10_a3", "/data"));
  CHECK(is_user(getpwuid(99003), 99003, "u0_i9003", "/data"));
  CHECK(is_user(getpwnam("u10_system"), 1001000, "u10_system", "/"));
  static const char* const kNobody[] = {"", "nobody else", "u0_a", "u0_a10000", "u0_a99999", "u0_wifi", "oem_1", "u0_a1_cache", "a12"};
  for (unsigned i = 0; i < sizeof kNobody / sizeof *kNobody; ++i) {
    errno = 0;
    CHECK(!getpwnam(kNobody[i]) && errno == ENOENT);
  }
  static const unsigned kNone[] = {4, 2500, 6000, 7999, 20000, 50000, 89999, 100000, 1002000 - 1};
  for (unsigned i = 0; i < sizeof kNone / sizeof *kNone; ++i) {
    errno = 0;
    CHECK(!getpwuid(kNone[i]) && errno == ENOENT);
  }
  // The process's own user.
  const struct passwd* me = getpwuid(getuid());
  CHECK(me && me->pw_uid == getuid());
  CHECK(same(getlogin(), me->pw_name));
  char name[32];
  CHECK(getlogin_r(name, sizeof name) == 0 && same(name, me->pw_name));
  CHECK(getlogin_r(name, 3) == ERANGE);
  return 0;
}

int users_in_buffers(void) {
  struct passwd entry, *found = &entry;
  char buffer[512];
  errno = 77;
  CHECK(getpwuid_r(10012, &entry, buffer, sizeof buffer, &found) == 0 && found == &entry);
  CHECK(is_user(&entry, 10012, "u0_a12", "/data"));
  CHECK(entry.pw_name >= buffer && entry.pw_name < buffer + sizeof buffer);
  CHECK(getpwnam("root") && same(entry.pw_name, "u0_a12"));  // apart from getpwnam's own
  CHECK(getpwnam_r("system", &entry, buffer, sizeof buffer, &found) == 0 && found == &entry && entry.pw_uid == 1000);
  CHECK(getpwnam_r("nobody else", &entry, buffer, sizeof buffer, &found) == ENOENT && !found);
  found = &entry;
  CHECK(getpwuid_r(0, &entry, buffer, 100, &found) == ERANGE && !found);
  struct group group, *g = &group;
  CHECK(getgrgid_r(3003, &group, buffer, sizeof buffer, &g) == 0 && g == &group && same(group.gr_name, "inet"));
  CHECK(group.gr_mem[0] >= buffer && group.gr_mem[0] < buffer + sizeof buffer && same(group.gr_mem[0], "inet") && !group.gr_mem[1]);
  CHECK(getgrnam_r("u0_a12_cache", &group, buffer, sizeof buffer, &g) == 0 && group.gr_gid == 20012);
  CHECK(getgrnam_r("absent", &group, buffer, sizeof buffer, &g) == ENOENT && !g);
  CHECK(getgrgid_r(0, &group, buffer, 50, &g) == ERANGE && !g);
  CHECK(errno == 77);  // the error is returned, errno kept
  return 0;
}

static int is_group(const struct group* g, unsigned id, const char* name) {
  return g && g->gr_gid == id && same(g->gr_name, name) && !g->gr_passwd && same(g->gr_mem[0], name) && !g->gr_mem[1];
}

int groups(void) {
  static const struct { unsigned id; const char* name; } kGroups[] = {
      {0, "root"}, {3003, "inet"}, {9997, "everybody"}, {2999, "oem_2999"}, {10012, "u0_a12"}, {20012, "u0_a12_cache"},
      {30012, "u0_a12_ext"}, {40012, "u0_a12_ext_cache"}, {50012, "all_a12"}, {90001, "u0_i1"}, {1020012, "u10_a12_cache"},
      {1001000, "u10_system"}};
  for (unsigned i = 0; i < sizeof kGroups / sizeof *kGroups; ++i) {
    if (!is_group(getgrgid(kGroups[i].id), kGroups[i].id, kGroups[i].name)) return (int)(1000 + i);
    if (!is_group(getgrnam(kGroups[i].name), kGroups[i].id, kGroups[i].name)) return (int)(2000 + i);
  }
  errno = 0;
  CHECK(!getgrgid(1050012) && errno == ENOENT);  // the shared groups are the first user's
  errno = 0;
  CHECK(!getgrnam("u10_all_a12") && errno == ENOENT);
  return 0;
}

int everybody(void) {
  setpwent();
  const struct passwd* p = getpwent();
  CHECK(is_user(p, 0, "root", "/"));
  int oem = 0, apps = 0, isolated = 0, all = 1;
  unsigned last = 0;
  while ((p = getpwent())) {
    ++all;
    oem += !strncmp(p->pw_name, "oem_", 4);
    apps += !strncmp(p->pw_name, "u0_a", 4);
    isolated += !strncmp(p->pw_name, "u0_i", 4);
    last = p->pw_uid;
  }
  CHECK(oem == 1100 && apps == 10000 && isolated == 10000 && last == 99999);
  CHECK(all > 21200 && all < 21300);  // and the platform's own
  CHECK(!getpwent());  // the end stays the end
  setpwent();
  CHECK(is_user(getpwent(), 0, "root", "/"));
  CHECK(is_user(getpwuid(1000), 1000, "system", "/"));  // does not move the place
  CHECK(is_user(getpwent(), 1, "daemon", "/"));
  endpwent();
  int groups = 0;
  setgrent();
  while (getgrent()) ++groups;
  CHECK(groups == all + 40000);  // the applications' cache, external and shared groups
  endgrent();
  CHECK(is_group(getgrent(), 0, "root"));
  setgrent();
  return 0;
}
