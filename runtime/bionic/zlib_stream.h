#pragma once
// zlib's deflate and inflate streams on miniz's bare compressor and decompressor (tdefl, tinfl),
// for libz.so (zlib.cpp, gzfile.cpp). miniz's own zlib-like layer knows neither gzip, nor preset
// dictionaries, nor windows under 32 KB, and its inflate cannot go on after Z_FINISH met a small
// output buffer; the framing, the checks and the stream states are done here, as zlib does.
//
// Differences from zlib: the compressed bytes are not the same (the format is); Z_BLOCK and Z_TREES
// do not stop at a block's boundary (inflateMark then never says where in one the reading is); the text of
// an error inside a block does not say which one, and a distance beyond the start of the data is only caught
// by the check value.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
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

// zlib.h's gz_header (LP64): what deflateSetHeader writes in a gzip header and inflateGetHeader reads from it.
struct GzHeader {
  int32_t text;
  uint64_t time;
  int32_t xflags, os;
  uint8_t* extra;
  uint32_t extra_len, extra_max;
  uint8_t* name;
  uint32_t name_max;
  uint8_t* comment;
  uint32_t comm_max;
  int32_t hcrc, done;
};
static_assert(sizeof(GzHeader) == 80);

class Inflate {
 public:
  // inflateInit2's windowBits: -8..-15 raw, 8..15 zlib (0: the window its header names), +16 gzip,
  // +32 zlib or gzip. False (and nothing changed) for another value.
  bool reset(int window_bits);
  // inflateReset; with `keep`, inflateResetKeep: the data already given out stays what a match may refer to.
  void reset(bool keep = false);
  int run(Io& io, int flush);
  int set_dictionary(const uint8_t* data, size_t size);
  // The data given out that a match may refer to (inflateGetDictionary), the oldest first; its size.
  size_t dictionary(uint8_t* to) const;
  // inflateSync: goes on at the next marker of a full flush (00 00 FF FF), after data it cannot read.
  int sync(Io& io);
  bool at_sync_point() const;
  int prime(int bits, int value);
  void validate(bool check) { verify_ = check && !raw_; }
  bool set_header(GzHeader* header);
  bool raw() const { return raw_; }
  // Data decoded and not given out: there may be none left to read.
  bool pending() const { return window_left_ != 0; }
  uint32_t check() const { return check_; }        // z_stream.adler
  const char* message() const { return message_; }  // null without an error

 private:
  enum class Mode { kHead, kExtraLength, kExtra, kName, kComment, kHeadCrc, kDictId, kDict, kBody, kTrailer, kDone, kBad, kSync };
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
  size_t history_ = 0;                       // given out (or a dictionary), behind window_pos_
  bool verify_ = true;                       // the check values count
  bool known_ = false;                       // the format was read in the header
  size_t matched_ = 0;                       // of the marker inflateSync looks for
  GzHeader* header_ = nullptr;               // the caller's
  size_t field_ = 0;                         // bytes of the header's field read so far
};

// inflateBack: a raw stream decoded in the caller's window, which is also the output buffer. `in` gives the
// next input (0: none left), `out` takes what is decoded (not 0: stop).
class InflateBack {
 public:
  InflateBack(int window_bits, uint8_t* window) : window_(window), size_(size_t(1) << window_bits) {}
  // Io's input: what is there first, then what is left; null when `in` had no more.
  template <typename In, typename Out>
  int run(Io& io, In in, Out out) {
    tinfl_init(&tinfl_);
    size_t at = 0;
    int result = kOk;
    while (result == kOk) {
      size_t used = io.in_size, made = size_ - at;
      const tinfl_status status = tinfl_decompress(&tinfl_, used ? io.in : &none_, &used, window_, window_ + at, &made,
                                                   TINFL_FLAG_HAS_MORE_INPUT);
      if (io.in) io.in += used;
      io.in_size -= used;
      at += made;
      if (status < 0) {
        result = kDataError;
      } else if (status == TINFL_STATUS_DONE) {
        result = kStreamEnd;
      } else if (at == size_) {
        at = 0;
        if (out(window_, size_)) return kBufError;
      } else if (!io.in_size && !(io.in_size = in(&io.in))) {
        io.in = nullptr;
        result = kBufError;
      }
    }
    if (at && out(window_, at) && result == kStreamEnd) result = kBufError;
    return result;
  }

 private:
  uint8_t* window_;
  size_t size_;
  uint8_t none_ = 0;
  tinfl_decompressor tinfl_{};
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
  std::unique_ptr<Deflate> clone() const;
  // The last data given, which a match may refer to (deflateGetDictionary), the oldest first; its size.
  size_t dictionary(uint8_t* to) const;
  // Bytes compressed that wait for room, and bits of the one not complete.
  std::pair<size_t, int> waiting() const { return {pending_.size() - pending_pos_, int(tdefl_->m_bits_in)}; }
  int prime(int bits, int value);
  void tune(int max_chain);
  bool set_header(const GzHeader* header);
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
  const GzHeader* header_ = nullptr;  // the caller's
};

}  // namespace aa::bionic::zlib
