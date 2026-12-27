// Library of the bionic tests (test_bionic.cpp, bionic_zlib_*): libz.so and scanf on a stream as an
// NDK library uses them. z_stream, gzFile_s and the gzgetc macro are zlib.h's (LP64), the constants
// too. Each function returns 0, or the number of the first check that failed.
#include <stddef.h>
#include <stdint.h>

typedef struct {
  const uint8_t* next_in; uint32_t avail_in; unsigned long total_in;
  uint8_t* next_out; uint32_t avail_out; unsigned long total_out;
  const char* msg; void* state; void* zalloc; void* zfree; void* opaque;
  int data_type; unsigned long adler; unsigned long reserved;
} z_stream;
struct gzFile_s { unsigned have; unsigned char* next; int64_t pos; };
typedef struct gzFile_s* gzFile;
#define gzgetc_inline(g) ((g)->have ? ((g)->have--, (g)->pos++, *((g)->next)++) : gzgetc(g))
typedef struct __sFILE FILE;

extern int inflateInit2_(z_stream*, int, const char*, int);
extern int deflateInit2_(z_stream*, int, int, int, int, int, const char*, int);
extern int inflate(z_stream*, int);
extern int deflate(z_stream*, int);
extern int inflateEnd(z_stream*);
extern int deflateEnd(z_stream*);
extern int inflateReset2(z_stream*, int);
extern int deflateParams(z_stream*, int, int);
extern unsigned long deflateBound(z_stream*, unsigned long);
extern int inflateSetDictionary(z_stream*, const uint8_t*, unsigned);
extern int deflateSetDictionary(z_stream*, const uint8_t*, unsigned);
extern int compress(uint8_t*, unsigned long*, const uint8_t*, unsigned long);
extern int uncompress(uint8_t*, unsigned long*, const uint8_t*, unsigned long);
extern unsigned long compressBound(unsigned long);
extern unsigned long crc32(unsigned long, const uint8_t*, unsigned);
extern unsigned long adler32(unsigned long, const uint8_t*, unsigned);
extern const uint32_t* get_crc_table(void);
extern const char* zlibVersion(void);
extern gzFile gzopen(const char*, const char*);
extern int gzbuffer(gzFile, unsigned);
extern int gzread(gzFile, void*, unsigned);
extern int gzwrite(gzFile, const void*, unsigned);
extern int gzputs(gzFile, const char*);
extern int gzputc(gzFile, int);
extern int gzprintf(gzFile, const char*, ...);
extern char* gzgets(gzFile, char*, int);
extern int gzgetc(gzFile);
extern int gzungetc(int, gzFile);
extern int gzflush(gzFile, int);
extern int gzsetparams(gzFile, int, int);
extern int64_t gzseek(gzFile, int64_t, int);
extern int64_t gztell(gzFile);
extern int64_t gzoffset(gzFile);
extern int gzrewind(gzFile);
extern int gzeof(gzFile);
extern int gzdirect(gzFile);
extern const char* gzerror(gzFile, int*);
extern int gzclose(gzFile);
typedef struct {
  int text; unsigned long time; int xflags, os;
  uint8_t* extra; unsigned extra_len, extra_max;
  uint8_t* name; unsigned name_max;
  uint8_t* comment; unsigned comm_max;
  int hcrc, done;
} gz_header;
extern int inflateCopy(z_stream*, z_stream*);
extern int deflateCopy(z_stream*, z_stream*);
extern int inflateGetDictionary(z_stream*, uint8_t*, unsigned*);
extern int deflateGetDictionary(z_stream*, uint8_t*, unsigned*);
extern int inflateReset(z_stream*);
extern int inflateResetKeep(z_stream*);
extern int inflateSync(z_stream*);
extern int inflateSyncPoint(z_stream*);
extern int inflatePrime(z_stream*, int, int);
extern int inflateValidate(z_stream*, int);
extern int inflateUndermine(z_stream*, int);
extern long inflateMark(z_stream*);
extern int inflateGetHeader(z_stream*, gz_header*);
extern int deflateSetHeader(z_stream*, gz_header*);
extern int deflatePending(z_stream*, unsigned*, int*);
extern int deflatePrime(z_stream*, int, int);
extern int deflateTune(z_stream*, int, int, int, int);
extern int inflateBackInit_(z_stream*, int, uint8_t*, const char*, int);
extern int inflateBack(z_stream*, unsigned (*)(void*, const uint8_t**), void*, int (*)(void*, uint8_t*, unsigned), void*);
extern int inflateBackEnd(z_stream*);
extern unsigned long crc32_combine(unsigned long, unsigned long, long);
extern unsigned long crc32_combine_gen(long);
extern unsigned long crc32_combine_op(unsigned long, unsigned long, unsigned long);
extern unsigned long adler32_combine(unsigned long, unsigned long, long);
extern int compress2_z(uint8_t*, size_t*, const uint8_t*, size_t, int);
extern int uncompress_z(uint8_t*, size_t*, const uint8_t*, size_t);
extern unsigned long zlibCompileFlags(void);
extern const char* const z_errmsg[10];
extern const char deflate_copyright[], inflate_copyright[];
extern FILE* fopen(const char*, const char*);
extern int fclose(FILE*);
extern size_t fread(void*, size_t, size_t, FILE*);
extern size_t fwrite(const void*, size_t, size_t, FILE*);
extern int fputs(const char*, FILE*);
extern int fgetc(FILE*);
extern int feof(FILE*);
extern int ferror(FILE*);
extern int fscanf(FILE*, const char*, ...);
extern int sscanf(const char*, const char*, ...);
extern int snprintf(char*, size_t, const char*, ...);
extern int memcmp(const void*, const void*, size_t);
extern void* memcpy(void*, const void*, size_t);
extern int strcmp(const char*, const char*);
extern size_t strlen(const char*);
extern char* strstr(const char*, const char*);
extern void free(void*);
extern void* memset(void*, int, size_t);

enum { Z_NO_FLUSH, Z_PARTIAL_FLUSH, Z_SYNC_FLUSH, Z_FULL_FLUSH, Z_FINISH };
enum { Z_OK = 0, Z_STREAM_END = 1, Z_NEED_DICT = 2, Z_STREAM_ERROR = -2, Z_DATA_ERROR = -3, Z_BUF_ERROR = -5, Z_VERSION_ERROR = -6 };
#define VERSION "1.3.1", (int)sizeof(z_stream)

// 88 bytes made by zlib itself (Python's): "AnyAndroid lit un vrai flux gzip. " twelve times, level 9, in a gzip
// member with an extra field, a name, a comment and the header's CRC.
static const uint8_t kGzip[] = {
    0x1f, 0x8b, 0x08, 0x1e, 0x00, 0x00, 0x00, 0x00, 0x02, 0x03, 0x05, 0x00, 0x41, 0x41, 0x01, 0x00,
    0x21, 0x6e, 0x6f, 0x6d, 0x2e, 0x74, 0x78, 0x74, 0x00, 0x63, 0x6f, 0x6d, 0x6d, 0x65, 0x6e, 0x74,
    0x61, 0x69, 0x72, 0x65, 0x00, 0xaa, 0x63, 0x73, 0xcc, 0xab, 0x74, 0xcc, 0x4b, 0x29, 0xca, 0xcf,
    0x4c, 0x51, 0xc8, 0xc9, 0x2c, 0x51, 0x28, 0xcd, 0x53, 0x28, 0x2b, 0x4a, 0xcc, 0x54, 0x48, 0xcb,
    0x29, 0xad, 0x50, 0x48, 0xaf, 0xca, 0x2c, 0xd0, 0x53, 0x70, 0x1c, 0x55, 0x31, 0x00, 0x2a, 0x00,
    0x9a, 0xcc, 0x1d, 0x6a, 0x98, 0x01, 0x00, 0x00,
};
static const char kPhrase[] = "AnyAndroid lit un vrai flux gzip. ";
enum { kTextSize = 408 };

static int is_text(const uint8_t* p) {
  for (int i = 0; i < kTextSize; ++i) {
    if (p[i] != (uint8_t)kPhrase[i % (sizeof kPhrase - 1)]) return 0;
  }
  return 1;
}

// The gzip member read with windowBits `bits`, `in_step` bytes given and `out_step` asked at a time.
static int read_member(int bits, unsigned in_step, unsigned out_step, int flush) {
  uint8_t out[kTextSize + 8];
  z_stream z = {0};
  if (inflateInit2_(&z, bits, VERSION) != Z_OK) return 1;
  unsigned in = 0, n = 0;
  int r = Z_OK;
  for (int guard = 0; r != Z_STREAM_END; ++guard) {
    if (guard > 100000 || n > sizeof out) return 2;
    if (z.avail_in == 0 && in < sizeof kGzip) {
      z.next_in = kGzip + in;
      z.avail_in = in_step < sizeof kGzip - in ? in_step : (unsigned)sizeof kGzip - in;
      in += z.avail_in;
    }
    z.next_out = out + n;
    z.avail_out = out_step < sizeof out - n ? out_step : (unsigned)sizeof out - n;
    unsigned room = z.avail_out;
    r = inflate(&z, flush);
    n += room - z.avail_out;
    if (r != Z_OK && r != Z_STREAM_END && r != Z_BUF_ERROR) return 3;
  }
  if (n != kTextSize || !is_text(out)) return 4;
  if (z.total_in != sizeof kGzip || z.total_out != kTextSize) return 5;
  if (z.adler != crc32(0, out, kTextSize)) return 6;
  return inflateEnd(&z) == Z_OK ? 0 : 7;
}

static int read_damaged(unsigned at, const char* message) {
  uint8_t copy[sizeof kGzip], out[kTextSize + 8];
  memcpy(copy, kGzip, sizeof copy);
  copy[at] ^= 0x40;
  z_stream z = {0};
  if (inflateInit2_(&z, 31, VERSION) != Z_OK) return 0;
  z.next_in = copy, z.avail_in = sizeof copy, z.next_out = out, z.avail_out = sizeof out;
  int ok = inflate(&z, Z_NO_FLUSH) == Z_DATA_ERROR && z.msg && strcmp(z.msg, message) == 0;
  ok = ok && inflate(&z, Z_NO_FLUSH) == Z_DATA_ERROR;
  return inflateEnd(&z) == Z_OK && ok;
}

int gzip_streams(void) {
  if (sizeof(z_stream) != 112) return 1;
  int r;
  if ((r = read_member(31, 4096, 4096, Z_NO_FLUSH))) return 10 + r;
  if ((r = read_member(47, 1, 7, Z_SYNC_FLUSH))) return 20 + r;
  if ((r = read_member(32, 13, 1, Z_NO_FLUSH))) return 30 + r;
  // Z_FINISH with too small an output: Z_BUF_ERROR, and the stream goes on.
  if ((r = read_member(31, 4096, 50, Z_FINISH))) return 40 + r;
  if (!read_damaged(0, "incorrect header check")) return 50;
  if (!read_damaged(2, "unknown compression method")) return 51;
  if (!read_damaged(3, "unknown header flags set") && !read_damaged(20, "header crc mismatch")) return 52;
  if (!read_damaged(20, "header crc mismatch")) return 53;
  if (!read_damaged(sizeof kGzip - 6, "incorrect data check")) return 54;
  if (!read_damaged(sizeof kGzip - 2, "incorrect length check")) return 55;
  // The zlib format refuses gzip; inflateReset2 changes the format.
  uint8_t out[kTextSize + 8];
  z_stream z = {0};
  if (inflateInit2_(&z, 15, VERSION) != Z_OK) return 60;
  z.next_in = kGzip, z.avail_in = sizeof kGzip, z.next_out = out, z.avail_out = sizeof out;
  if (inflate(&z, Z_NO_FLUSH) != Z_DATA_ERROR || strcmp(z.msg, "incorrect header check") != 0) return 61;
  if (inflateReset2(&z, 31) != Z_OK || z.total_in != 0 || z.msg) return 62;
  z.next_in = kGzip, z.avail_in = sizeof kGzip, z.next_out = out, z.avail_out = sizeof out;
  if (inflate(&z, Z_NO_FLUSH) != Z_STREAM_END || !is_text(out)) return 63;
  if (inflateReset2(&z, 64) != Z_STREAM_ERROR || inflateReset2(&z, 7) != Z_STREAM_ERROR) return 64;
  if (inflateEnd(&z) != Z_OK || inflateEnd(&z) != Z_STREAM_ERROR) return 65;
  if (inflateInit2_(&z, 15, "2.0", (int)sizeof z) != Z_VERSION_ERROR || inflateInit2_(&z, 15, "1.3.1", 111) != Z_VERSION_ERROR) return 66;
  if (get_crc_table()[1] != 0x77073096u || get_crc_table()[255] != 0x2d02ef8du) return 67;
  if (zlibVersion()[0] != '1') return 68;
  return 0;
}

static uint8_t g_data[150000], g_packed[200000], g_back[150008];
static void make_data(uint32_t seed) {
  for (size_t i = 0; i < sizeof g_data; ++i) {
    seed = seed * 1103515245u + 12345u;
    g_data[i] = i % 7000 < 3500 ? (uint8_t)("abcdefgh"[(seed >> 16) & 7]) : (uint8_t)(seed >> 16);
  }
}

// Written by deflate with every kind of frame, read back by inflate.
int written_streams(void) {
  static const int kBits[] = {15, -15, 31, 9, -9, 25, 12};
  make_data(1);
  for (int k = 0; k < 7; ++k) {
    for (int level = 0; level <= 9; level += 3) {
      z_stream z = {0};
      const int code = 1 + k * 10 + level;
      if (deflateInit2_(&z, level, 8, kBits[k], 8, 0, VERSION) != Z_OK) return code;
      const unsigned long bound = deflateBound(&z, sizeof g_data);
      if (bound > sizeof g_packed) return code;
      z.next_in = g_data, z.avail_in = sizeof g_data, z.next_out = g_packed, z.avail_out = (unsigned)bound;
      if (deflate(&z, Z_FINISH) != Z_STREAM_END || deflateEnd(&z) != Z_OK) return code;
      const unsigned size = (unsigned)z.total_out;
      if (kBits[k] > 15 && (g_packed[0] != 0x1f || g_packed[1] != 0x8b || g_packed[9] != 3)) return code;
      z_stream y = {0};
      if (inflateInit2_(&y, kBits[k], VERSION) != Z_OK) return code;
      y.next_in = g_packed, y.avail_in = size, y.next_out = g_back, y.avail_out = sizeof g_back;
      if (inflate(&y, Z_FINISH) != Z_STREAM_END || y.total_out != sizeof g_data || inflateEnd(&y) != Z_OK) return code;
      if (memcmp(g_back, g_data, sizeof g_data) != 0) return code;
    }
  }
  // deflateParams in the middle, then a dictionary in each format.
  z_stream z = {0};
  if (deflateInit2_(&z, 0, 8, 15, 8, 0, VERSION) != Z_OK) return 100;
  z.next_out = g_packed, z.avail_out = sizeof g_packed, z.next_in = g_data, z.avail_in = 70000;
  if (deflate(&z, Z_NO_FLUSH) != Z_OK || deflateParams(&z, 9, 0) != Z_OK || z.total_out < 70000) return 101;
  z.avail_in = sizeof g_data - 70000;
  if (deflate(&z, Z_FINISH) != Z_STREAM_END || z.total_out > 135000 || deflateEnd(&z) != Z_OK) return 102;
  unsigned long size = sizeof g_back;
  if (uncompress(g_back, &size, g_packed, z.total_out) != Z_OK || size != sizeof g_data || memcmp(g_back, g_data, size) != 0) return 103;
  for (int raw = 0; raw < 2; ++raw) {
    const int bits = raw ? -15 : 15;
    z_stream d = {0}, i = {0};
    if (deflateInit2_(&d, 6, 8, bits, 8, 0, VERSION) != Z_OK) return 110;
    if (deflateSetDictionary(&d, g_data + 3500, 3000) != Z_OK) return 111;
    d.next_in = g_data + 3500, d.avail_in = 3000, d.next_out = g_packed, d.avail_out = sizeof g_packed;
    if (deflate(&d, Z_FINISH) != Z_STREAM_END || d.total_out > 200) return 112;  // random data, all in the dictionary
    deflateEnd(&d);
    if (inflateInit2_(&i, bits, VERSION) != Z_OK) return 113;
    if (raw && inflateSetDictionary(&i, g_data + 3500, 3000) != Z_OK) return 114;
    i.next_in = g_packed, i.avail_in = (unsigned)d.total_out, i.next_out = g_back, i.avail_out = sizeof g_back;
    int r = inflate(&i, Z_NO_FLUSH);
    if (!raw) {
      if (r != Z_NEED_DICT || i.adler != adler32(1, g_data + 3500, 3000)) return 115;
      if (inflateSetDictionary(&i, g_data, 3000) != Z_DATA_ERROR || inflateSetDictionary(&i, g_data + 3500, 3000) != Z_OK) return 116;
      r = inflate(&i, Z_NO_FLUSH);
    }
    if (r != Z_STREAM_END || i.total_out != 3000 || memcmp(g_back, g_data + 3500, 3000) != 0) return 117;
    inflateEnd(&i);
  }
  // One call: compress, uncompress, and their errors.
  size = sizeof g_packed;
  if (compressBound(sizeof g_data) > size || compress(g_packed, &size, g_data, sizeof g_data) != Z_OK) return 120;
  unsigned long back = 1000;
  if (uncompress(g_back, &back, g_packed, size) != Z_BUF_ERROR || back != 1000) return 121;
  back = sizeof g_back;
  if (uncompress(g_back, &back, g_packed, size / 2) != Z_DATA_ERROR) return 122;
  return 0;
}

static uint8_t g_other[200000];

// Copies in the middle of a stream: the two go on alone, to the same end.
int copied_streams(void) {
  make_data(3);
  static const int kBits[] = {15, -15, 31, 10};
  for (int k = 0; k < 4; ++k) {
    const int code = 1 + k * 20;
    z_stream a = {0}, b = {0};
    if (deflateInit2_(&a, 6, 8, kBits[k], 8, 0, VERSION) != Z_OK) return code;
    a.next_in = g_data, a.avail_in = 90000, a.next_out = g_packed, a.avail_out = sizeof g_packed;
    if (deflate(&a, Z_NO_FLUSH) != Z_OK || deflateCopy(&b, &a) != Z_OK) return code + 1;
    const unsigned long start = a.total_out;
    memcpy(g_other, g_packed, start);
    b.next_out = g_other + start;
    a.avail_in = b.avail_in = sizeof g_data - 90000;
    if (b.next_in != g_data + 90000 || b.total_in != 90000) return code + 2;
    if (deflate(&a, Z_FINISH) != Z_STREAM_END || deflateEnd(&a) != Z_OK) return code + 3;
    if (deflate(&b, Z_FINISH) != Z_STREAM_END || deflateEnd(&b) != Z_OK) return code + 4;
    if (a.total_out != b.total_out || a.adler != b.adler || memcmp(g_packed, g_other, a.total_out) != 0) return code + 5;
    z_stream c = {0}, d = {0};
    if (inflateInit2_(&c, kBits[k], VERSION) != Z_OK) return code + 6;
    c.next_in = g_packed, c.avail_in = (unsigned)a.total_out, c.next_out = g_back, c.avail_out = 50001;
    if (inflate(&c, Z_NO_FLUSH) != Z_OK || c.total_out != 50001 || inflateCopy(&d, &c) != Z_OK) return code + 7;
    memcpy(g_other, g_back, 50001);
    d.next_out = g_other + 50001;
    c.avail_out = d.avail_out = sizeof g_back - 50001;
    if (inflate(&c, Z_FINISH) != Z_STREAM_END || inflateEnd(&c) != Z_OK) return code + 8;
    if (inflate(&d, Z_FINISH) != Z_STREAM_END || inflateEnd(&d) != Z_OK) return code + 9;
    if (c.total_out != sizeof g_data || d.total_out != sizeof g_data || d.adler != c.adler) return code + 10;
    if (memcmp(g_back, g_data, sizeof g_data) != 0 || memcmp(g_other, g_data, sizeof g_data) != 0) return code + 11;
  }
  z_stream none = {0};
  if (deflateCopy(&none, &none) != Z_STREAM_ERROR || inflateCopy(&none, 0) != Z_STREAM_ERROR) return 90;
  return 0;
}

// The gzip header's fields, written and read back, whole and byte by byte; and those of zlib's member.
int gzip_headers(void) {
  uint8_t extra[8], name[16], comment[8];
  gz_header h = {0};
  h.extra = extra, h.extra_max = sizeof extra, h.name = name, h.name_max = sizeof name;
  h.comment = comment, h.comm_max = sizeof comment;
  z_stream z = {0};
  if (inflateInit2_(&z, 47, VERSION) != Z_OK || inflateGetHeader(&z, &h) != Z_OK || h.done != 0) return 1;
  z.next_out = g_back, z.avail_out = sizeof g_back;
  int r = Z_OK;
  for (unsigned i = 0; i < sizeof kGzip && r == Z_OK; ++i) {
    z.next_in = kGzip + i, z.avail_in = 1;
    r = inflate(&z, Z_NO_FLUSH);
  }
  if (r != Z_STREAM_END || !is_text(g_back) || h.done != 1) return 2;
  if (h.text || h.time || h.xflags != 2 || h.os != 3 || !h.hcrc) return 3;
  if (h.extra_len != 5 || memcmp(extra, "AA\x01\x00!", 5) != 0 || strcmp((char*)name, "nom.txt") != 0) return 4;
  if (memcmp(comment, "commenta", 8) != 0) return 5;  // what fits of "commentaire"

  gz_header w = {0};
  w.text = 1, w.time = 0x6950abcdul, w.os = 255, w.hcrc = 1;
  w.extra = (uint8_t*)"suppl\0ment", w.extra_len = 11, w.name = (uint8_t*)"données.bin", w.comment = (uint8_t*)"";
  z_stream d = {0};
  if (deflateInit2_(&d, 9, 8, 31, 8, 0, VERSION) != Z_OK || deflateSetHeader(&d, &w) != Z_OK) return 10;
  if (deflateBound(&d, 100) < 100 + 18 + 13 + 13 + 1 + 2) return 11;
  d.next_in = (uint8_t*)kPhrase, d.avail_in = 34, d.next_out = g_packed, d.avail_out = sizeof g_packed;
  if (deflate(&d, Z_FINISH) != Z_STREAM_END || deflateEnd(&d) != Z_OK || g_packed[3] != 31) return 12;
  if (inflateReset(&z) != Z_OK) return 13;
  memset(&h, 0, sizeof h);
  h.extra = extra, h.extra_max = 3, h.name = name, h.name_max = sizeof name;
  if (inflateGetHeader(&z, &h) != Z_OK) return 14;
  z.next_in = g_packed, z.avail_in = (unsigned)d.total_out, z.next_out = g_back, z.avail_out = sizeof g_back;
  if (inflate(&z, Z_NO_FLUSH) != Z_STREAM_END || z.total_out != 34 || memcmp(g_back, kPhrase, 34) != 0) return 15;
  if (h.done != 1 || h.text != 1 || h.time != 0x6950abcdul || h.os != 255 || h.xflags != 2 || !h.hcrc) return 16;
  if (h.extra_len != 11 || memcmp(extra, "sup\x00!", 5) != 0 || strcmp((char*)name, "données.bin") != 0) return 17;

  // Without the optional fields, their pointers become null; of a zlib stream, done is -1.
  if (deflateInit2_(&d, 1, 8, 31, 8, 0, VERSION) != Z_OK) return 20;
  d.next_in = (uint8_t*)kPhrase, d.avail_in = 34, d.next_out = g_packed, d.avail_out = sizeof g_packed;
  if (deflate(&d, Z_FINISH) != Z_STREAM_END || deflateEnd(&d) != Z_OK) return 21;
  if (inflateReset(&z) != Z_OK || inflateGetHeader(&z, &h) != Z_OK) return 22;
  z.next_in = g_packed, z.avail_in = (unsigned)d.total_out, z.next_out = g_back, z.avail_out = sizeof g_back;
  if (inflate(&z, Z_NO_FLUSH) != Z_STREAM_END || h.done != 1 || h.extra || h.name || h.comment || h.hcrc || h.xflags != 4) return 23;
  unsigned long size = sizeof g_packed;
  if (compress(g_packed, &size, g_data, 1000) != Z_OK || inflateReset(&z) != Z_OK || inflateGetHeader(&z, &h) != Z_OK) return 24;
  z.next_in = g_packed, z.avail_in = (unsigned)size, z.next_out = g_back, z.avail_out = sizeof g_back;
  if (inflate(&z, Z_NO_FLUSH) != Z_STREAM_END || h.done != -1 || inflateEnd(&z) != Z_OK) return 25;
  // Of a gzip stream only.
  if (inflateInit2_(&z, 15, VERSION) != Z_OK || inflateGetHeader(&z, &h) != Z_STREAM_ERROR) return 26;
  inflateEnd(&z);
  if (deflateInit2_(&z, 1, 8, 15, 8, 0, VERSION) != Z_OK || deflateSetHeader(&z, &w) != Z_STREAM_ERROR) return 27;
  deflateEnd(&z);
  return 0;
}

struct source { const uint8_t* at; size_t left, step; };
static unsigned give(void* context, const uint8_t** next) {
  struct source* s = context;
  const size_t n = s->left < s->step ? s->left : s->step;
  *next = s->at;
  s->at += n, s->left -= n;
  return (unsigned)n;
}
struct sink { uint8_t* to; size_t size, limit; };
static int take(void* context, uint8_t* data, unsigned n) {
  struct sink* s = context;
  if (s->size + n > s->limit) return 1;
  memcpy(s->to + s->size, data, n);
  s->size += n;
  return 0;
}

// Bits in front of a raw stream, damaged data passed over, dictionaries read back, inflateBack, checks combined.
int stream_details(void) {
  make_data(4);
  z_stream d = {0}, i = {0};
  unsigned bytes = 9, size = 0;
  int bits = 9;
  if (deflateInit2_(&d, 6, 8, -15, 8, 0, VERSION) != Z_OK || deflateTune(&d, 8, 16, 128, 4) != Z_OK) return 1;
  if (deflatePrime(&d, 5, 0x1fff5) != Z_OK || deflatePending(&d, &bytes, &bits) != Z_OK || bytes != 0 || bits != 5) return 2;
  if (deflatePrime(&d, 17, 0) != Z_BUF_ERROR) return 3;
  d.next_in = g_data, d.avail_in = 60000, d.next_out = g_packed, d.avail_out = 100;
  if (deflate(&d, Z_FINISH) != Z_OK || deflatePending(&d, &bytes, 0) != Z_OK || bytes < 1000) return 4;
  d.avail_out = sizeof g_packed - 100;
  if (deflate(&d, Z_FINISH) != Z_STREAM_END || deflatePending(&d, &bytes, &bits) != Z_OK || bytes || bits) return 5;
  if ((g_packed[0] & 31) != 0x15 || deflateEnd(&d) != Z_OK) return 6;
  if (inflateInit2_(&i, -15, VERSION) != Z_OK || inflatePrime(&i, 3, g_packed[0] >> 5) != Z_OK) return 7;
  i.next_in = g_packed + 1, i.avail_in = (unsigned)d.total_out - 1, i.next_out = g_back, i.avail_out = sizeof g_back;
  if (inflate(&i, Z_FINISH) != Z_STREAM_END || i.total_out != 60000 || memcmp(g_back, g_data, 60000) != 0) return 8;
  if (inflateMark(&i) != -65536 || inflateUndermine(&i, 1) != Z_DATA_ERROR) return 9;

  // The last 32 KB, read back from both sides; inflateResetKeep keeps them.
  if (inflateGetDictionary(&i, g_other, &size) != Z_OK || size != 32768 || memcmp(g_other, g_data + 60000 - 32768, size) != 0) return 10;
  if (inflateResetKeep(&i) != Z_OK || inflateGetDictionary(&i, 0, &size) != Z_OK || size != 32768) return 11;
  if (inflateReset(&i) != Z_OK || inflateGetDictionary(&i, 0, &size) != Z_OK || size != 0 || inflateEnd(&i) != Z_OK) return 12;
  if (deflateInit2_(&d, 6, 8, 15, 8, 0, VERSION) != Z_OK) return 13;
  d.next_in = g_data, d.avail_in = 1000, d.next_out = g_packed, d.avail_out = sizeof g_packed;
  if (deflate(&d, Z_NO_FLUSH) != Z_OK || deflateGetDictionary(&d, g_other, &size) != Z_OK) return 14;
  if (size != 1000 || memcmp(g_other, g_data, 1000) != 0) return 15;
  d.avail_in = 99000;
  if (deflate(&d, Z_NO_FLUSH) != Z_OK || deflateGetDictionary(&d, g_other, &size) != Z_OK) return 16;
  if (size != 32768 || memcmp(g_other, g_data + 100000 - 32768, size) != 0) return 17;

  // A full flush in the middle: after damage, inflateSync goes on from there.
  if (deflate(&d, Z_FULL_FLUSH) != Z_OK) return 20;
  const unsigned long middle = d.total_out;
  d.avail_in = 50000;
  if (deflate(&d, Z_FINISH) != Z_STREAM_END || deflateEnd(&d) != Z_OK) return 21;
  if (memcmp(g_packed + middle - 4, "\x00\x00\xff\xff", 4) != 0) return 22;
  if (inflateInit2_(&i, 15, VERSION) != Z_OK) return 23;
  i.next_in = g_packed, i.avail_in = (unsigned)middle - 4, i.next_out = g_back, i.avail_out = sizeof g_back;
  if (inflate(&i, Z_SYNC_FLUSH) != Z_OK || i.total_out != 100000 || inflateSyncPoint(&i) != 1) return 24;
  if (inflateReset(&i) != Z_OK || inflateSyncPoint(&i) != 0) return 25;
  memcpy(g_other, g_packed, d.total_out);
  for (int k = 0; k < 40; ++k) g_other[2 + k] = 0xff;  // a block type that does not exist
  i.next_in = g_other, i.avail_in = (unsigned)d.total_out, i.next_out = g_back, i.avail_out = sizeof g_back;
  if (inflate(&i, Z_NO_FLUSH) != Z_DATA_ERROR || inflate(&i, Z_NO_FLUSH) != Z_DATA_ERROR) return 26;
  int r = inflateSync(&i);
  // Random data may hold the marker too: the true one is then further on.
  while (r == Z_OK && i.total_in < middle) r = inflateSync(&i);
  if (r != Z_OK || i.total_in != middle) return 27;
  i.next_out = g_back, i.avail_out = sizeof g_back;
  if (inflate(&i, Z_NO_FLUSH) != Z_STREAM_END || memcmp(g_back, g_data + 100000, 50000) != 0 || i.avail_out != sizeof g_back - 50000) return 28;
  if (inflateReset(&i) != Z_OK) return 29;
  i.next_in = (const uint8_t*)"rien ici", i.avail_in = 8;
  if (inflateSync(&i) != Z_DATA_ERROR || i.avail_in != 0 || inflateSync(&i) != Z_BUF_ERROR || inflateEnd(&i) != Z_OK) return 30;

  // inflateValidate(0): the check value at the end says nothing.
  unsigned long whole = sizeof g_packed, back = sizeof g_back;
  if (compress(g_packed, &whole, g_data, 5000) != Z_OK) return 31;
  g_packed[whole - 1] ^= 1;
  if (uncompress(g_back, &back, g_packed, whole) != Z_DATA_ERROR) return 32;
  if (inflateInit2_(&i, 15, VERSION) != Z_OK || inflateValidate(&i, 0) != Z_OK) return 33;
  i.next_in = g_packed, i.avail_in = (unsigned)whole, i.next_out = g_back, i.avail_out = sizeof g_back;
  if (inflate(&i, Z_NO_FLUSH) != Z_STREAM_END || i.total_out != 5000 || inflateEnd(&i) != Z_OK) return 34;

  // inflateBack: two sizes of window, the input by pieces, what follows the stream given back.
  static uint8_t window[32768];
  for (int w = 9; w <= 15; w += 6) {
    if (deflateInit2_(&d, 6, 8, -w, 8, 0, VERSION) != Z_OK) return 40;
    d.next_in = g_data, d.avail_in = 100000, d.next_out = g_packed, d.avail_out = sizeof g_packed;
    if (deflate(&d, Z_FINISH) != Z_STREAM_END || deflateEnd(&d) != Z_OK) return 41;
    memcpy(g_packed + d.total_out, "suite", 5);
    z_stream b = {0};
    if (inflateBackInit_(&b, w, window, VERSION) != Z_OK) return 42;
    struct source from = {g_packed + 10, d.total_out - 10 + 5, 1000};
    struct sink to = {g_back, 0, sizeof g_back};
    b.next_in = g_packed, b.avail_in = 10;
    if (inflateBack(&b, give, &from, take, &to) != Z_STREAM_END || to.size != 100000) return 43;
    if (memcmp(g_back, g_data, 100000) != 0) return 44;
    if (b.avail_in + from.left != 5 || memcmp(b.next_in, "suite", b.avail_in) != 0) return 45;
    // The end of the input, then of the output.
    from = (struct source){g_packed, d.total_out / 2, 777}, to.size = 0, b.next_in = 0;
    if (inflateBack(&b, give, &from, take, &to) != Z_BUF_ERROR || b.next_in || to.size < 30000 || memcmp(g_back, g_data, to.size) != 0) return 46;
    from = (struct source){g_packed, d.total_out, 777}, to.size = 0, to.limit = 60000, b.next_in = 0;
    if (inflateBack(&b, give, &from, take, &to) != Z_BUF_ERROR || !b.next_in || to.size > 60000) return 47;
    from = (struct source){(const uint8_t*)"\xff\xff\xff", 3, 3}, b.next_in = 0;
    if (inflateBack(&b, give, &from, take, &to) != Z_DATA_ERROR || !b.msg) return 48;
    if (inflateBackEnd(&b) != Z_OK || inflateBackEnd(&b) != Z_STREAM_ERROR) return 49;
  }

  // Checks of two blocks joined.
  for (unsigned n = 0; n <= 150000; n = n * 7 + 1) {
    const unsigned rest = sizeof g_data - n;
    const unsigned long c1 = crc32(0, g_data, n), c2 = crc32(0, g_data + n, rest), all = crc32(0, g_data, sizeof g_data);
    if (crc32_combine(c1, c2, rest) != all || crc32_combine_op(c1, c2, crc32_combine_gen(rest)) != all) return 50;
    if (adler32_combine(adler32(1, g_data, n), adler32(1, g_data + n, rest), rest) != adler32(1, g_data, sizeof g_data)) return 51;
  }
  if (crc32_combine_gen(-1) != 0 || crc32_combine(1, 2, -1) != 0 || adler32_combine(1, 2, -1) != 0xffffffffu) return 52;
  size_t packed = sizeof g_packed, unpacked = sizeof g_back;
  if (compress2_z(g_packed, &packed, g_data, sizeof g_data, 9) != Z_OK) return 53;
  if (uncompress_z(g_back, &unpacked, g_packed, packed) != Z_OK || unpacked != sizeof g_data) return 54;
  if (zlibCompileFlags() != 0xa9 || strcmp(z_errmsg[0], "need dictionary") != 0 || strcmp(z_errmsg[5], "data error") != 0) return 55;
  if (!strstr(deflate_copyright, "deflate 1.3") || !strstr(inflate_copyright, "inflate 1.3")) return 56;
  return 0;
}

static const char* in_dir(const char* dir, const char* name) {
  static char path[256];
  snprintf(path, sizeof path, "%s/%s", dir, name);
  return path;
}
static size_t whole_file(const char* path, uint8_t* to, size_t room) {
  FILE* f = fopen(path, "rb");
  if (!f) return 0;
  size_t n = fread(to, 1, room, f);
  fclose(f);
  return n;
}
static int put_file(const char* path, const void* from, size_t n) {
  FILE* f = fopen(path, "wb");
  return f && fwrite(from, 1, n, f) == n && fclose(f) == 0;
}

int gzip_files(const char* dir) {
  char line[64];
  const char* path = in_dir(dir, "texte.gz");
  gzFile f = gzopen(path, "wb9");
  if (!f || gzdirect(f)) return 1;
  if (gzputs(f, "première ligne\n") != 16 || gzputc(f, 'x') != 'x' || gzprintf(f, "=%d %s\n", 42, "ok") != 7) return 2;
  if (gztell(f) != 24 || gzseek(f, 6, 1) != 30 || gzputs(f, "\n") != 1) return 3;
  if (gzflush(f, Z_SYNC_FLUSH) != Z_OK || gzsetparams(f, 1, 0) != Z_OK) return 4;
  make_data(2);
  if (gzwrite(f, g_data, 100000) != 100000 || gztell(f) != 100031) return 5;
  if (gzread(f, line, 1) != -1 || gzseek(f, 0, 0) != -1 || gzclose(f) != Z_OK) return 6;
  // A real gzip member: inflate reads it alone.
  const size_t size = whole_file(path, g_packed, sizeof g_packed);
  z_stream z = {0};
  if (inflateInit2_(&z, 31, VERSION) != Z_OK) return 7;
  z.next_in = g_packed, z.avail_in = (unsigned)size, z.next_out = g_back, z.avail_out = sizeof g_back;
  if (size > 90000 || inflate(&z, Z_FINISH) != Z_STREAM_END || z.total_out != 100031 || z.avail_in) return 8;
  inflateEnd(&z);
  if (memcmp(g_back, "première ligne\nx=42 ok\n\0\0\0\0\0\0\n", 31) != 0) return 9;

  // "a" adds a member; the reader joins them.
  if (!(f = gzopen(path, "ab")) || gzputs(f, "fin") != 3 || gzclose(f) != Z_OK) return 10;
  if (!(f = gzopen(path, "rb")) || gzbuffer(f, 1000) != 0 || gzdirect(f)) return 11;
  if (!gzgets(f, line, sizeof line) || strcmp(line, "première ligne\n") != 0) return 12;
  if (!gzgets(f, line, 4) || strcmp(line, "x=4") != 0 || gztell(f) != 19) return 13;
  if (gzgetc_inline(f) != '2' || gzgetc(f) != ' ' || gzungetc('_', f) != '_' || gzgetc_inline(f) != '_' || gztell(f) != 21) return 14;
  if (gzseek(f, 31, 0) != 31 || gzread(f, g_back, 100000) != 100000 || memcmp(g_back, g_data, 100000) != 0) return 15;
  if (gzread(f, line, 3) != 3 || memcmp(line, "fin", 3) != 0 || gzeof(f)) return 16;
  if (gzread(f, line, 1) != 0 || !gzeof(f) || gzgetc(f) != -1 || gzgets(f, line, 9)) return 17;
  if (gzrewind(f) != 0 || gzeof(f) || gzseek(f, 100031, 1) != 100031 || gzgetc(f) != 'f') return 18;
  if (gzseek(f, 2, 0) != 2 || gzgetc(f) != 'e' || gzclose(f) != Z_OK) return 19;

  // What follows the last member is ignored, a file cut short is not.
  path = in_dir(dir, "suite.gz");
  uint8_t copy[sizeof kGzip + 9];
  memcpy(copy, kGzip, sizeof kGzip);
  memcpy(copy + sizeof kGzip, "remplissage", 9);
  if (!put_file(path, copy, sizeof copy) || !(f = gzopen(path, "r"))) return 20;
  if (gzread(f, g_back, sizeof g_back) != kTextSize || !is_text(g_back) || !gzeof(f) || gzclose(f) != Z_OK) return 21;
  int err = 0;
  if (!put_file(path, kGzip, sizeof kGzip - 12) || !(f = gzopen(path, "r"))) return 22;
  const int part = gzread(f, g_back, sizeof g_back);
  if (part < 34 || part > kTextSize || memcmp(g_back, kPhrase, 34) != 0) return 23;
  if (!strstr(gzerror(f, &err), "suite.gz: unexpected end of file") || err != Z_BUF_ERROR || gzclose(f) != Z_BUF_ERROR) return 24;
  copy[sizeof kGzip - 6] ^= 1;
  if (!put_file(path, copy, sizeof kGzip) || !(f = gzopen(path, "r"))) return 25;
  gzread(f, g_back, sizeof g_back);
  if (!strstr(gzerror(f, &err), ": incorrect data check") || err != Z_DATA_ERROR || gzread(f, line, 1) != -1 || gzclose(f) != Z_OK) return 26;

  // A file that is not gzip is read as it is, and "T" writes one.
  path = in_dir(dir, "brut.txt");
  if (!(f = gzopen(path, "wT")) || !gzdirect(f) || gzputs(f, "un\ndeux\n") != 8 || gzclose(f) != Z_OK) return 30;
  if (whole_file(path, g_back, 100) != 8 || memcmp(g_back, "un\ndeux\n", 8) != 0) return 31;
  if (!(f = gzopen(path, "r")) || !gzdirect(f) || !gzgets(f, line, 9) || strcmp(line, "un\n") != 0) return 32;
  if (gzseek(f, 1, 0) != 1 || gzgetc(f) != 'n' || gzseek(f, 1, 1) != 3 || !gzgets(f, line, 9) || strcmp(line, "deux\n") != 0) return 33;
  if (gzoffset(f) != 8 || gzclose(f) != Z_OK) return 34;
  if (gzopen(in_dir(dir, "absent.gz"), "r") || gzopen(path, "r+") || gzopen(path, "b") || gzclose(0) != Z_STREAM_ERROR) return 35;
  return 0;
}

int stream_scanf(const char* dir) {
  const char* path = in_dir(dir, "scan.txt");
  FILE* f = fopen(path, "wb");
  if (!f || fputs("mire 640x480 +0x1F -7\n 3.25e2xyz nan 1e+ [clé=valeur]\n0b101 0x 12345678", f) < 0) return 1;
  for (int i = 0; i < 5000; ++i) fputs(" 17", f);  // over the stream's buffer
  if (fputs(" fin", f) < 0 || fclose(f) != 0 || !(f = fopen(path, "rb"))) return 2;
  char word[8], key[8], value[16];
  int w = 0, h = 0, i = 0, n = 0;
  unsigned x = 0;
  if (fscanf(f, "%7s %dx%d%x%i%n", word, &w, &h, &x, &i, &n) != 5) return 3;
  if (strcmp(word, "mire") != 0 || w != 640 || h != 480 || x != 31 || i != -7 || n != 21) return 4;
  double d = 0;
  float nan = 0, none = 5;
  if (fscanf(f, "%lf", &d) != 1 || d != 325.0 || fgetc(f) != 'x') return 5;
  if (fscanf(f, "yz%f%f", &nan, &none) != 2 || nan == nan || none != 1) return 6;
  if (fgetc(f) != 'e' || fgetc(f) != '+') return 7;  // given back: no digit follows
  char* text = 0;
  if (fscanf(f, " [%7[^=]=%m[^]]]", key, &text) != 2 || strcmp(key, "cl\xc3\xa9") != 0 || strcmp(text, "valeur") != 0) return 8;
  free(text);
  signed char byte = 0;
  short part[4] = {1, 1, 1, 1};
  int64_t big = 0;
  if (fscanf(f, "%i%w8d", &i, &byte) != 2 || i != 5 || byte != 0) return 9;  // "0b101", then "0" of "0x"
  if (fgetc(f) != 'x' || fscanf(f, "%3hd%*2d%ld", &part[1], &big) != 2 || part[0] != 1 || part[1] != 123 || part[2] != 1 || big != 678) return 10;
  int count = 0, sum = 0;
  while (fscanf(f, "%d", &i) == 1) ++count, sum += i;
  if (count != 5000 || sum != 85000 || feof(f)) return 11;
  if (fscanf(f, "%15s%d", value, &i) != 1 || strcmp(value, "fin") != 0 || !feof(f) || fscanf(f, "%d", &i) != -1) return 12;
  if (ferror(f) || fclose(f) != 0) return 13;
  // The same on a string: ranges, %%, %p, %b, wide characters, and EOF before any assignment.
  void* p = 0;
  wchar_t wide[8];
  if (sscanf("a-c9%7", "%4[a-c9-]%%%d", word, &i) != 2 || strcmp(word, "a-c9") != 0 || i != 7) return 14;
  if (sscanf("0xfeed 1101", "%p%b", &p, &i) != 2 || p != (void*)0xfeed || i != 13) return 15;
  if (sscanf("\xc3\xa9t\xc3\xa9 z", "%ls", wide) != 1 || wide[0] != 0xe9 || wide[1] != 't' || wide[2] != 0xe9 || wide[3] != 0) return 16;
  if (sscanf("5", "%*d%d", &i) != -1 || sscanf("5 x", "%*d%d", &i) != 0 || sscanf("infinity.", "%lf", &d) != 1 || d < 1e308) return 17;
  if (sscanf("-", "%d", &i) != 0 || sscanf("08", "%i", &i) != 1 || i != 0) return 18;
  return 0;
}
