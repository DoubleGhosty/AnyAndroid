#pragma once
// zlib's deflate and inflate streams on miniz's bare compressor and decompressor (tdefl, tinfl),
// for libz.so (zlib.cpp, gzfile.cpp). miniz's own zlib-like layer knows neither gzip, nor preset
// dictionaries, nor windows under 32 KB, and its inflate cannot go on after Z_FINISH met a small
// output buffer; the framing, the checks and the stream states are done here, as zlib does.
//
// Differences from zlib: the compressed bytes are not the same (the format is); Z_BLOCK and Z_TREES
// do not stop at a block's boundary; the text of an error inside a block does not say which one, and
// a distance beyond the start of the data is only caught by the check value.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "miniz.h"

namespace aa::bionic::zlib {

constexpr int kOk = 0, kStreamEnd = 1, kNeedDict = 2, kErrno = -1, kStreamError = -2, kDataError = -3, kMemError = -4,
              kBufError = -5, kVersionError = -6;
constexpr int kNoFlush = 0, kPartialFlush = 1, kSyncFlush = 2, kFullFlush = 3, kFinish = 4, kBlock = 5, kTrees = 6;
constexpr size_t kWindow = 32768;

// The caller's buffers, advanced by what is read and written.
struct Io {
  const uint8_t* in = nullptr;
  size_t in_size = 0;
  uint8_t* out = nullptr;
  size_t out_size = 0;
};

class Inflate {
 public:
  // inflateInit2's windowBits: -8..-15 raw, 8..15 zlib (0: the window its header names), +16 gzip,
  // +32 zlib or gzip. False (and nothing changed) for another value.
  bool reset(int window_bits);
  void reset();
  int run(Io& io, int flush);
  int set_dictionary(const uint8_t* data, size_t size);
  bool raw() const { return raw_; }
  // Data decoded and not given out: there may be none left to read.
  bool pending() const { return window_left_ != 0; }
  uint32_t check() const { return check_; }        // z_stream.adler
  const char* message() const { return message_; }  // null without an error

 private:
  enum class Mode { kHead, kExtraLength, kExtra, kName, kComment, kHeadCrc, kDictId, kDict, kBody, kTrailer, kDone, kBad };
  bool gather(Io& io, size_t n);
  void header(Io& io);
  int fail(const char* message);

  int window_bits_ = 15;
  bool raw_ = false, zlib_ = true, gzip_ = false;
  Mode mode_ = Mode::kHead;
  bool is_gzip_ = false;  // what the header said
  uint8_t head_[10] = {};
  size_t have_ = 0, extra_ = 0;
  uint8_t flags_ = 0;
  uint32_t head_crc_ = 0, check_ = 1;
  uint64_t size_ = 0;  // of the data given out
  const char* message_ = nullptr;
  tinfl_decompressor tinfl_{};
  bool body_done_ = false, body_bad_ = false;
  std::vector<uint8_t> window_;
  size_t window_pos_ = 0, window_left_ = 0;  // decoded, not given out yet
};

class Deflate {
 public:
  // deflateInit2's windowBits: -9..-15 raw, 8..15 zlib, +16 gzip.
  bool reset(int window_bits, int level, int strategy);
  void reset();
  int run(Io& io, int flush);
  int set_dictionary(const uint8_t* data, size_t size);
  // deflateParams: the input already given keeps the old parameters.
  int params(Io& io, int level, int strategy);
  uint64_t bound(uint64_t size) const;
  bool raw() const { return raw_; }
  uint32_t check() const { return check_; }
  uint32_t dictionary_check() const { return dictionary_check_; }
  // Data was given and the stream not ended (deflateEnd's Z_DATA_ERROR).
  bool unfinished() const { return head_done_ && (!finished_ || pending_pos_ < pending_.size()); }

 private:
  static constexpr int kNothing = -1;
  static mz_bool put(const void* data, int size, void* self);
  void head();
  void compress(const uint8_t* data, size_t size, tdefl_flush flush);
  void feed(Io& io);
  bool drain(Io& io);
  unsigned tdefl_flags() const;

  std::unique_ptr<tdefl_compressor> tdefl_;
  int window_bits_ = 15, level_ = 6, strategy_ = 0;
  bool raw_ = false, gzip_ = false, head_done_ = false, finished_ = false, has_dictionary_ = false;
  uint32_t check_ = 1, dictionary_check_ = 0;
  uint64_t size_ = 0;
  size_t since_full_ = 0;     // bytes the matcher may reach back to
  int flushed_ = kNothing;  // the last flush done since the last input
  std::vector<uint8_t> pending_;
  size_t pending_pos_ = 0;
};

}  // namespace aa::bionic::zlib
