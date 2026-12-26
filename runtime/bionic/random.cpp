// The generators whose sequences a seed decides, as bionic links them (android-17.0.0_r1): NetBSD's
// random.c (rand is random there), rand_r.c and the drand48 family. A program that seeds one gets
// the numbers it gets on Android. arc4random, getrandom and getentropy: the system's randomness
// (Windows' generator).
#include <windows.h>
// bcrypt.h needs windows.h first.
#include <bcrypt.h>

#include <cmath>
#include <cstdint>
#include <mutex>

#include "bionic/internal.h"

namespace aa::bionic {

namespace {

// --- random --------------------------------------------------------------------------------------

// The degree of each type's polynomial and the distance between its two terms; type 0 is a linear
// congruential generator. A state array starts with a word that holds the type and the place.
constexpr uint32_t kTypes = 5;
constexpr int kDegrees[kTypes] = {0, 7, 15, 31, 63};
constexpr int kSeparations[kTypes] = {0, 3, 1, 3, 1};

std::mutex g_random_lock;
uint32_t g_default_state[32] = {
    3,  // the type: x**31 + x**3 + 1, seeded with 1
    0x991539b1, 0x16a5bce3, 0x6774a4cd, 0x3e01511e, 0x4e508aaa, 0x61048c05, 0xf5500617, 0x846b7115,
    0x6a19892c, 0x896a97af, 0xdb48f936, 0x14898454, 0x37ffd106, 0xb58bff9c, 0x59e17104, 0xcf918a49,
    0x09378c83, 0x52c7a471, 0x8d293ea9, 0x1f4fc301, 0xc3db71be, 0x39b44e1c, 0xf8a44ef9, 0x4c8b80b1,
    0x19edc328, 0x87bf4bdd, 0xc9b240e5, 0xe9ee4b1b, 0x4382aee7, 0x535b6b41, 0xf3bec5da};
struct Generator {
  uint32_t* state = &g_default_state[1];
  uint32_t type = 3;
  uint32_t *front = &g_default_state[4], *rear = &g_default_state[1], *end = &g_default_state[32];
  int degree() const { return kDegrees[type]; }
  int separation() const { return kSeparations[type]; }
  uint32_t header() const { return type ? kTypes * uint32_t(rear - state) + type : 0; }
} g_random;  // under g_random_lock

uint32_t next_random() {
  Generator& g = g_random;
  if (g.type == 0) return g.state[0] = (g.state[0] * 1103515245 + 12345) & 0x7fffffff;
  const uint32_t value = ((*g.front += *g.rear) >> 1) & 0x7fffffff;
  if (++g.front >= g.end) {
    g.front = g.state;
    ++g.rear;
  } else if (++g.rear >= g.end) {
    g.rear = g.state;
  }
  return value;
}
void seed_random(uint32_t seed) {
  Generator& g = g_random;
  g.state[0] = seed;
  if (g.type == 0) return;
  for (int i = 1; i < g.degree(); ++i) {
    // x[n + 1] = 7^5 * x[n] mod (2^31 - 1), without overflow (Park and Miller).
    const int32_t x = int32_t(g.state[i - 1]);
    int32_t t = 16807 * (x % 127773) - 2836 * (x / 127773);
    if (t <= 0) t += 0x7fffffff;
    g.state[i] = uint32_t(t);
  }
  g.front = &g.state[g.separation()];
  g.rear = &g.state[0];
  for (int i = 0; i < 10 * g.degree(); ++i) next_random();
}

int64_t AA_SYSV bi_random() {
  std::lock_guard<std::mutex> lock(g_random_lock);
  return next_random();
}
void AA_SYSV bi_srandom(uint32_t seed) {
  std::lock_guard<std::mutex> lock(g_random_lock);
  seed_random(seed);
}
int AA_SYSV bi_rand() { return int(bi_random()); }
int AA_SYSV bi_rand_r(uint32_t* seed) { return int((*seed = *seed * 1103515245 + 12345) & 0x7fffffff); }
// The state before, null (and nothing changed but the place noted in it) for less than 8 bytes.
char* AA_SYSV bi_initstate(uint32_t seed, char* memory, size_t size) {
  std::lock_guard<std::mutex> lock(g_random_lock);
  Generator& g = g_random;
  uint32_t* before = &g.state[-1];
  *before = g.header();
  if (size < 8) return nullptr;
  g.type = size < 32 ? 0 : size < 64 ? 1 : size < 128 ? 2 : size < 256 ? 3 : 4;
  auto* words = reinterpret_cast<uint32_t*>(memory);
  g.state = words + 1;
  g.end = &g.state[g.degree()];
  seed_random(seed);
  words[0] = g.header();
  return reinterpret_cast<char*>(before);
}
char* AA_SYSV bi_setstate(char* memory) {
  std::lock_guard<std::mutex> lock(g_random_lock);
  Generator& g = g_random;
  auto* words = reinterpret_cast<uint32_t*>(memory);
  const uint32_t type = words[0] % kTypes, rear = words[0] / kTypes;
  uint32_t* before = &g.state[-1];
  *before = g.header();
  g.type = type;
  g.state = words + 1;
  if (type) {
    g.rear = &g.state[rear];
    g.front = &g.state[(rear + uint32_t(g.separation())) % uint32_t(g.degree())];
  }
  g.end = &g.state[g.degree()];
  return reinterpret_cast<char*>(before);
}

// --- drand48 -------------------------------------------------------------------------------------

// X[n + 1] = a X[n] + c mod 2^48; the seed, the multiplier and the addend of the process, which
// the functions given a seed of their own use too (all but the seed).
constexpr uint16_t kSeed[3] = {0x330e, 0xabcd, 0x1234};
constexpr uint64_t kMultiplier = 0x5deece66d, kMask48 = (uint64_t(1) << 48) - 1;
constexpr uint16_t kAddend = 0xb;
uint16_t g_seed48[3] = {kSeed[0], kSeed[1], kSeed[2]};
uint64_t g_multiplier = kMultiplier;
uint16_t g_addend = kAddend;

uint64_t join48(const uint16_t x[3]) { return x[0] | uint64_t(x[1]) << 16 | uint64_t(x[2]) << 32; }
void step48(uint16_t x[3]) {
  const uint64_t v = (g_multiplier * join48(x) + g_addend) & kMask48;
  x[0] = uint16_t(v);
  x[1] = uint16_t(v >> 16);
  x[2] = uint16_t(v >> 32);
}
double AA_SYSV bi_erand48(uint16_t x[3]) {
  step48(x);
  return std::ldexp(double(join48(x)), -48);
}
int64_t AA_SYSV bi_nrand48(uint16_t x[3]) {
  step48(x);
  return x[2] * 32768 + (x[1] >> 1);
}
int64_t AA_SYSV bi_jrand48(uint16_t x[3]) {
  step48(x);
  return int16_t(x[2]) * 65536 + x[1];
}
double AA_SYSV bi_drand48() { return bi_erand48(g_seed48); }
int64_t AA_SYSV bi_lrand48() { return bi_nrand48(g_seed48); }
int64_t AA_SYSV bi_mrand48() { return bi_jrand48(g_seed48); }

void set48(uint16_t x0, uint16_t x1, uint16_t x2, uint64_t multiplier, uint16_t addend) {
  g_seed48[0] = x0;
  g_seed48[1] = x1;
  g_seed48[2] = x2;
  g_multiplier = multiplier;
  g_addend = addend;
}
void AA_SYSV bi_srand48(int64_t seed) {
  set48(kSeed[0], uint16_t(seed), uint16_t(uint64_t(seed) >> 16), kMultiplier, kAddend);
}
uint16_t* AA_SYSV bi_seed48(const uint16_t x[3]) {
  static uint16_t before[3];
  std::memcpy(before, g_seed48, sizeof before);
  set48(x[0], x[1], x[2], kMultiplier, kAddend);
  return before;
}
void AA_SYSV bi_lcong48(const uint16_t p[7]) { set48(p[0], p[1], p[2], join48(p + 3), p[6]); }

// --- the system's randomness ---------------------------------------------------------------------

void AA_SYSV bi_arc4random_buf(void* buf, size_t n) {
  if (n && BCryptGenRandom(nullptr, static_cast<PUCHAR>(buf), ULONG(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
    fatal("arc4random: BCryptGenRandom failed");
  }
}
uint32_t AA_SYSV bi_arc4random() {
  uint32_t v;
  bi_arc4random_buf(&v, sizeof(v));
  return v;
}
uint32_t AA_SYSV bi_arc4random_uniform(uint32_t bound) {
  if (bound < 2) return 0;
  uint32_t min = uint32_t(-bound) % bound;  // rejects the biased low values
  for (;;) {
    uint32_t r = bi_arc4random();
    if (r >= min) return r % bound;
  }
}
// getrandom(2): GRND_NONBLOCK, GRND_RANDOM and GRND_INSECURE (the last two exclude each other); the
// system's generator is always ready. At most 32 MiB - 1 at once.
int64_t AA_SYSV bi_getrandom(void* buf, size_t n, uint32_t flags) {
  constexpr uint32_t kRandom = 2, kInsecure = 4;
  if ((flags & ~7u) || (flags & (kRandom | kInsecure)) == (kRandom | kInsecure)) return fail(kEINVAL);
  if (n > 0x1ffffff) n = 0x1ffffff;
  bi_arc4random_buf(buf, n);
  return int64_t(n);
}
int AA_SYSV bi_getentropy(void* buf, size_t n) {
  if (n > 256) return fail(kEINVAL);  // GETENTROPY_MAX
  bi_arc4random_buf(buf, n);
  return 0;
}

}  // namespace

void add_random(Table& t) {
  t["random"] = addr(&bi_random);
  t["srandom"] = addr(&bi_srandom);
  t["rand"] = addr(&bi_rand);
  t["srand"] = addr(&bi_srandom);
  t["rand_r"] = addr(&bi_rand_r);
  t["initstate"] = addr(&bi_initstate);
  t["setstate"] = addr(&bi_setstate);
  t["drand48"] = addr(&bi_drand48);
  t["erand48"] = addr(&bi_erand48);
  t["lrand48"] = addr(&bi_lrand48);
  t["nrand48"] = addr(&bi_nrand48);
  t["mrand48"] = addr(&bi_mrand48);
  t["jrand48"] = addr(&bi_jrand48);
  t["srand48"] = addr(&bi_srand48);
  t["seed48"] = addr(&bi_seed48);
  t["lcong48"] = addr(&bi_lcong48);
  t["arc4random"] = addr(&bi_arc4random);
  t["arc4random_buf"] = addr(&bi_arc4random_buf);
  t["arc4random_uniform"] = addr(&bi_arc4random_uniform);
  t["getrandom"] = addr(&bi_getrandom);
  t["getentropy"] = addr(&bi_getentropy);
}

}  // namespace aa::bionic
