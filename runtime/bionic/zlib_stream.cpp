#include "zlib_stream.h"

#include <algorithm>
#include <cstring>

namespace aa::bionic::zlib {

namespace {

constexpr uint8_t kTextFlag = 1, kHeadCrcFlag = 2, kExtraFlag = 4, kNameFlag = 8, kCommentFlag = 16;

uint32_t adler32(uint32_t a, const uint8_t* p, size_t n) { return uint32_t(mz_adler32(a, p, n)); }
uint32_t crc32(uint32_t c, const uint8_t* p, size_t n) { return uint32_t(mz_crc32(c, p, n)); }
uint32_t big(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
uint32_t little(const uint8_t* p) { return uint32_t(p[3]) << 24 | uint32_t(p[2]) << 16 | uint32_t(p[1]) << 8 | p[0]; }

// zlib's RANK: how strong a flush is (Z_BLOCK between none and partial).
int rank(int flush) { return flush * 2 - (flush > 4 ? 9 : 0); }

}  // namespace

// --- Inflate --------------------------------------------------------------------------------------

bool Inflate::reset(int window_bits) {
  int bits = window_bits;
  bool raw = false, zlib = true, gzip = false;
  if (bits < 0) {
    if (bits < -15) return false;
    raw = true, zlib = false, bits = -bits;
  } else if (bits >= 48) {
    return false;
  } else if (bits >= 32) {
    gzip = true, bits -= 32;
  } else if (bits >= 16) {
    gzip = true, zlib = false, bits -= 16;
  }
  if (bits && (bits < 8 || bits > 15)) return false;
  raw_ = raw, zlib_ = zlib, gzip_ = gzip, window_bits_ = bits;
  verify_ = true;
  reset();
  return true;
}

void Inflate::reset(bool keep) {
  mode_ = raw_ ? Mode::kBody : Mode::kHead;
  is_gzip_ = body_done_ = body_bad_ = false;
  have_ = extra_ = 0;
  flags_ = 0;
  head_crc_ = 0;
  check_ = zlib_ ? 1 : 0;
  size_ = 0;
  message_ = nullptr;
  known_ = false;
  header_ = nullptr;
  field_ = matched_ = 0;
  tinfl_init(&tinfl_);
  if (keep && !window_.empty()) {
    history_ = std::min(history_, kWindow - window_left_);
    window_left_ = 0;
    return;
  }
  window_.assign(kWindow, 0);
  window_pos_ = window_left_ = history_ = 0;
}

int Inflate::fail(const char* message) {
  message_ = message;
  mode_ = Mode::kBad;
  return kDataError;
}

// The first `n` bytes of a field in head_, across calls; true once they are all there.
bool Inflate::gather(Io& io, size_t n) {
  while (have_ < n && io.in_size) {
    head_[have_++] = *io.in++;
    --io.in_size;
  }
  return have_ == n;
}

// The header, as far as the input goes.
void Inflate::header(Io& io) {
  while (io.in_size && mode_ < Mode::kDict) {
    switch (mode_) {
      case Mode::kHead: {
        if (have_ < 2 && !gather(io, 2)) return;
        if (gzip_ && head_[0] == 0x1f && head_[1] == 0x8b) {
          if (!gather(io, 10)) return;
          if (head_[2] != 8) return void(fail("unknown compression method"));
          if (head_[3] & 0xe0) return void(fail("unknown header flags set"));
          is_gzip_ = known_ = true;
          flags_ = head_[3];
          head_crc_ = crc32(0, head_, 10);
          if (header_) {
            header_->text = flags_ & kTextFlag;
            header_->time = little(head_ + 4);
            header_->xflags = head_[8];
            header_->os = head_[9];
          }
          mode_ = Mode::kExtraLength;
          break;
        }
        if (header_) header_->done = -1;  // not gzip
        if (!zlib_ || (head_[0] * 256 + head_[1]) % 31) return void(fail("incorrect header check"));
        if ((head_[0] & 15) != 8) return void(fail("unknown compression method"));
        const int bits = (head_[0] >> 4) + 8;
        if (bits > 15 || (window_bits_ && bits > window_bits_)) return void(fail("invalid window size"));
        known_ = true;
        check_ = 1;
        mode_ = head_[1] & 0x20 ? Mode::kDictId : Mode::kBody;
        break;
      }
      case Mode::kExtraLength:
        if (flags_ & kExtraFlag) {
          if (!gather(io, 2)) return;
          head_crc_ = crc32(head_crc_, head_, 2);
          extra_ = size_t(head_[0]) | size_t(head_[1]) << 8;
          if (header_) header_->extra_len = uint32_t(extra_);
        } else if (header_) {
          header_->extra = nullptr;
        }
        field_ = 0;
        mode_ = Mode::kExtra;
        break;
      case Mode::kExtra: {
        const size_t n = std::min(extra_, io.in_size);
        head_crc_ = crc32(head_crc_, io.in, n);
        if (header_ && header_->extra && field_ < header_->extra_max) {
          std::memcpy(header_->extra + field_, io.in, std::min<size_t>(n, header_->extra_max - field_));
        }
        io.in += n, io.in_size -= n, extra_ -= n, field_ += n;
        if (extra_) return;
        field_ = 0;
        mode_ = Mode::kName;
        break;
      }
      case Mode::kName:
      case Mode::kComment: {
        const bool name = mode_ == Mode::kName;
        if (flags_ & (name ? kNameFlag : kCommentFlag)) {
          const void* end = std::memchr(io.in, 0, io.in_size);
          const size_t n = end ? size_t(static_cast<const uint8_t*>(end) - io.in) + 1 : io.in_size;
          head_crc_ = crc32(head_crc_, io.in, n);
          if (header_) {
            uint8_t* const to = name ? header_->name : header_->comment;
            const size_t room = name ? header_->name_max : header_->comm_max;
            if (to && field_ < room) std::memcpy(to + field_, io.in, std::min(n, room - field_));
          }
          io.in += n, io.in_size -= n, field_ += n;
          if (!end) return;
        } else if (header_) {
          (name ? header_->name : header_->comment) = nullptr;
        }
        field_ = 0;
        mode_ = name ? Mode::kComment : Mode::kHeadCrc;
        break;
      }
      case Mode::kHeadCrc:
        if (flags_ & kHeadCrcFlag) {
          if (!gather(io, 2)) return;
          const uint32_t said = uint32_t(head_[0]) | uint32_t(head_[1]) << 8;
          if (verify_ && (head_crc_ & 0xffff) != said) return void(fail("header crc mismatch"));
        }
        if (header_) {
          header_->hcrc = (flags_ & kHeadCrcFlag) != 0;
          header_->done = 1;
        }
        check_ = 0;
        mode_ = Mode::kBody;
        break;
      case Mode::kDictId:
        if (!gather(io, 4)) return;
        check_ = big(head_);
        mode_ = Mode::kDict;
        break;
      default: return;
    }
    have_ = 0;
    if (mode_ == Mode::kBody) return;
  }
}

int Inflate::run(Io& io, int flush) {
  if (!io.out || (!io.in && io.in_size)) return kStreamError;
  const size_t in_before = io.in_size, out_before = io.out_size;
  int result = kOk;
  for (bool more = true; more;) {
    switch (mode_) {
      case Mode::kDict: return kNeedDict;
      case Mode::kBad: return kDataError;
      case Mode::kSync: return kStreamError;
      case Mode::kDone:
        result = kStreamEnd;
        more = false;
        break;
      case Mode::kBody: {
        if (window_left_) {
          const size_t n = std::min(window_left_, io.out_size);
          const uint8_t* from = window_.data() + window_pos_;
          std::memcpy(io.out, from, n);
          if (verify_ && !raw_) check_ = is_gzip_ ? crc32(check_, from, n) : adler32(check_, from, n);
          io.out += n, io.out_size -= n, size_ += n;
          history_ = std::min(history_ + n, kWindow);
          window_pos_ = (window_pos_ + n) % kWindow, window_left_ -= n;
          if (window_left_) {
            more = false;
            break;
          }
        }
        if (body_bad_) return fail("invalid block data");
        if (body_done_) {
          mode_ = raw_ ? Mode::kDone : Mode::kTrailer;
          break;
        }
        size_t in = io.in_size, out = kWindow - window_pos_;
        const tinfl_status status = tinfl_decompress(&tinfl_, io.in, &in, window_.data(), window_.data() + window_pos_, &out,
                                                     TINFL_FLAG_HAS_MORE_INPUT);
        io.in += in, io.in_size -= in;
        window_left_ = out;
        body_bad_ = status < 0;  // once what comes before is given out
        body_done_ = status == TINFL_STATUS_DONE;
        if (status == TINFL_STATUS_NEEDS_MORE_INPUT && !out) more = false;
        break;
      }
      case Mode::kTrailer: {
        if (!gather(io, is_gzip_ ? 8 : 4)) {
          more = false;
          break;
        }
        have_ = 0;
        if (verify_ && (is_gzip_ ? little(head_) : big(head_)) != check_) return fail("incorrect data check");
        if (verify_ && is_gzip_ && little(head_ + 4) != uint32_t(size_)) return fail("incorrect length check");
        mode_ = Mode::kDone;
        break;
      }
      default:
        header(io);
        if (mode_ < Mode::kDict) more = false;
        break;
    }
  }
  if (result == kOk && ((io.in_size == in_before && io.out_size == out_before) || flush == kFinish)) return kBufError;
  return result;
}

// A dictionary is the data before the first: raw, before any; zlib, when the header asks for it.
int Inflate::set_dictionary(const uint8_t* data, size_t size) {
  if (!data || (raw_ ? mode_ != Mode::kBody || window_left_ : mode_ != Mode::kDict)) return kStreamError;
  if (!raw_ && adler32(1, data, size) != check_) return kDataError;
  const size_t n = std::min(size, kWindow);
  for (size_t i = 0; i < n; ++i) window_[(window_pos_ + i) % kWindow] = data[size - n + i];
  window_pos_ = (window_pos_ + n) % kWindow;
  history_ = std::min(history_ + n, kWindow);
  if (!raw_) {
    check_ = 1;
    mode_ = Mode::kBody;
  }
  return kOk;
}

size_t Inflate::dictionary(uint8_t* to) const {
  // What is decoded and not given out has taken the place of the oldest.
  const size_t window = size_t(1) << (window_bits_ ? window_bits_ : 15);
  const size_t n = std::min({history_, kWindow - window_left_, window});
  for (size_t i = 0; to && i < n; ++i) to[i] = window_[(window_pos_ + kWindow - n + i) % kWindow];
  return n;
}

int Inflate::sync(Io& io) {
  // zlib's syncsearch, over what was read and not decoded, then the input.
  auto look_at = [&](uint8_t byte) {
    if (byte == (matched_ < 2 ? 0 : 0xff)) ++matched_;
    else matched_ = byte ? 0 : 4 - matched_;
  };
  const bool body = mode_ == Mode::kBody || mode_ == Mode::kBad;
  if (!io.in_size && (body ? tinfl_.m_num_bits < 8 : !have_)) return kBufError;
  if (mode_ != Mode::kSync) {
    matched_ = 0;
    if (body) {
      uint64_t bits = uint64_t(tinfl_.m_bit_buf) >> (tinfl_.m_num_bits & 7);
      for (unsigned n = tinfl_.m_num_bits / 8; n && matched_ < 4; --n, bits >>= 8) look_at(uint8_t(bits));
    } else {
      for (size_t i = 0; i < have_ && matched_ < 4; ++i) look_at(head_[i]);
    }
    mode_ = Mode::kSync;
  }
  while (io.in_size && matched_ < 4) {
    look_at(*io.in++);
    --io.in_size;
  }
  if (matched_ < 4) return kDataError;
  if (known_) verify_ = false;  // the check value says nothing of data with a hole
  else raw_ = true, zlib_ = gzip_ = verify_ = false;  // no header was read: only the data is there
  const bool gzip = is_gzip_, known = known_;
  reset();
  is_gzip_ = gzip, known_ = known;
  mode_ = Mode::kBody;
  return kOk;
}

// The four bytes a sync flush ends with are all that is missing (PPP leaves them out): at the length of a stored
// block, nothing of it read. tinfl reads that length byte by byte in its state 7.
bool Inflate::at_sync_point() const {
  return mode_ == Mode::kBody && !window_left_ && tinfl_.m_state == 7 && !tinfl_.m_counter && !tinfl_.m_num_bits;
}

// Bits in front of the input. Of a raw stream only: the headers are read by whole bytes here.
int Inflate::prime(int bits, int value) {
  if (!bits) return kOk;
  if (mode_ != Mode::kBody) return kStreamError;
  if (!tinfl_.m_state) {  // its first call forgets the bits it has: one without input
    size_t in = 0, out = kWindow - window_pos_;
    const uint8_t none = 0;
    tinfl_decompress(&tinfl_, &none, &in, window_.data(), window_.data() + window_pos_, &out, TINFL_FLAG_HAS_MORE_INPUT);
  }
  if (bits < 0) {
    tinfl_.m_bit_buf = 0;
    tinfl_.m_num_bits = 0;
    return kOk;
  }
  if (bits > 16 || tinfl_.m_num_bits + unsigned(bits) > 32) return kStreamError;
  tinfl_.m_bit_buf |= tinfl_bit_buf_t(unsigned(value) & ((1u << bits) - 1)) << tinfl_.m_num_bits;
  tinfl_.m_num_bits += unsigned(bits);
  return kOk;
}

bool Inflate::set_header(GzHeader* header) {
  if (!gzip_) return false;
  header_ = header;
  header->done = 0;
  return true;
}

// --- Deflate --------------------------------------------------------------------------------------

mz_bool Deflate::put(const void* data, int size, void* self) {
  auto& pending = static_cast<Deflate*>(self)->pending_;
  const auto* bytes = static_cast<const uint8_t*>(data);
  pending.insert(pending.end(), bytes, bytes + size);
  return MZ_TRUE;
}

unsigned Deflate::tdefl_flags() const { return tdefl_create_comp_flags_from_zip_params(level_, -15, strategy_); }

bool Deflate::reset(int window_bits, int level, int strategy) {
  int bits = window_bits;
  bool raw = false, gzip = false;
  if (bits < 0) raw = true, bits = -bits;
  else if (bits > 15) gzip = true, bits -= 16;
  if (level == -1) level = 6;
  if (bits < 8 || bits > 15 || (bits == 8 && (raw || gzip)) || level < 0 || level > 9 || strategy < 0 || strategy > 4) return false;
  raw_ = raw, gzip_ = gzip, window_bits_ = std::max(bits, 9), level_ = level, strategy_ = strategy;
  reset();
  return true;
}

void Deflate::reset() {
  if (!tdefl_) tdefl_ = std::make_unique<tdefl_compressor>();
  tdefl_init(tdefl_.get(), &Deflate::put, this, int(tdefl_flags()));
  head_done_ = finished_ = has_dictionary_ = false;
  check_ = raw_ || gzip_ ? 0 : 1;
  dictionary_check_ = 0;
  size_ = 0;
  since_full_ = 0;
  flushed_ = kNothing;
  pending_.clear();
  pending_pos_ = 0;
}

void Deflate::head() {
  if (head_done_) return;
  head_done_ = true;
  if (raw_) return;
  if (gzip_) {
    const uint8_t speed = level_ == 9 ? 2 : strategy_ >= 2 || level_ < 2 ? 4 : 0;
    const GzHeader none{0, 0, 0, 3 /* Unix */, nullptr, 0, 0, nullptr, 0, nullptr, 0, 0, 0};
    const GzHeader& h = header_ ? *header_ : none;
    const size_t start = pending_.size();
    const int flags = (h.text ? kTextFlag : 0) | (h.hcrc ? kHeadCrcFlag : 0) | (h.extra ? kExtraFlag : 0) |
                      (h.name ? kNameFlag : 0) | (h.comment ? kCommentFlag : 0);
    pending_.insert(pending_.end(), {0x1f, 0x8b, 8, uint8_t(flags), uint8_t(h.time), uint8_t(h.time >> 8), uint8_t(h.time >> 16),
                                     uint8_t(h.time >> 24), speed, uint8_t(h.os)});
    if (h.extra) {
      const uint32_t size = h.extra_len & 0xffff;
      pending_.insert(pending_.end(), {uint8_t(size), uint8_t(size >> 8)});
      pending_.insert(pending_.end(), h.extra, h.extra + size);
    }
    for (const uint8_t* text : {h.name, h.comment}) {
      if (text) pending_.insert(pending_.end(), text, text + std::strlen(reinterpret_cast<const char*>(text)) + 1);
    }
    if (h.hcrc) {
      const uint32_t crc = crc32(0, pending_.data() + start, pending_.size() - start);
      pending_.insert(pending_.end(), {uint8_t(crc), uint8_t(crc >> 8)});
    }
    return;
  }
  const unsigned speed = strategy_ >= 2 || level_ < 2 ? 0 : level_ < 6 ? 1 : level_ == 6 ? 2 : 3;
  unsigned header = (8u + (unsigned(window_bits_ - 8) << 4)) << 8 | speed << 6 | (has_dictionary_ ? 0x20u : 0u);
  header += 31 - header % 31;
  pending_.insert(pending_.end(), {uint8_t(header >> 8), uint8_t(header)});
  if (has_dictionary_) {
    for (int shift : {24, 16, 8, 0}) pending_.push_back(uint8_t(dictionary_check_ >> shift));
  }
}

void Deflate::compress(const uint8_t* data, size_t size, tdefl_flush flush) {
  tdefl_compress_buffer(tdefl_.get(), data, size, flush);
  since_full_ = flush == TDEFL_FULL_FLUSH ? 0 : since_full_ + size;
}

// Some input into the compressor. tdefl's matches reach 32 KB back: with a smaller window, a full
// flush makes it forget, so that no distance exceeds what the header (or the peer) allows.
void Deflate::feed(Io& io) {
  size_t n = std::min<size_t>(io.in_size, 65536);
  const size_t window = size_t(1) << window_bits_;
  if (window < kWindow) {
    if (since_full_ >= window) compress(nullptr, 0, TDEFL_FULL_FLUSH);
    n = std::min(n, window - since_full_);
  }
  if (!raw_) check_ = gzip_ ? crc32(check_, io.in, n) : adler32(check_, io.in, n);
  compress(io.in, n, TDEFL_NO_FLUSH);
  io.in += n, io.in_size -= n, size_ += n;
  flushed_ = kNothing;
}

// The compressed bytes waiting, to the caller; true when none is left.
bool Deflate::drain(Io& io) {
  const size_t n = std::min(pending_.size() - pending_pos_, io.out_size);
  if (n) std::memcpy(io.out, pending_.data() + pending_pos_, n);
  io.out += n, io.out_size -= n, pending_pos_ += n;
  if (pending_pos_ < pending_.size()) return false;
  pending_.clear();
  pending_pos_ = 0;
  return true;
}

int Deflate::run(Io& io, int flush) {
  if (flush < 0 || flush > kBlock || !io.out || (io.in_size && !io.in) || (finished_ && flush != kFinish)) return kStreamError;
  if (!io.out_size) return kBufError;
  if (finished_ && io.in_size) return kBufError;
  const size_t in_before = io.in_size, out_before = io.out_size;
  head();
  while (drain(io)) {
    if (io.in_size) {
      feed(io);
      continue;
    }
    if (finished_) return kStreamEnd;
    if (flush == kNoFlush) break;
    // One marker by flush, however many calls its output takes.
    if (flush != kFinish && flushed_ != kNothing && rank(flush) <= rank(flushed_)) break;
    flushed_ = flush;
    if (flush != kFinish) {
      compress(nullptr, 0, flush == kFullFlush ? TDEFL_FULL_FLUSH : TDEFL_SYNC_FLUSH);
      continue;
    }
    compress(nullptr, 0, TDEFL_FINISH);
    finished_ = true;
    if (gzip_) {
      for (uint32_t v : {check_, uint32_t(size_)}) {
        for (int shift : {0, 8, 16, 24}) pending_.push_back(uint8_t(v >> shift));
      }
    } else if (!raw_) {
      for (int shift : {24, 16, 8, 0}) pending_.push_back(uint8_t(check_ >> shift));
    }
  }
  return io.in_size == in_before && io.out_size == out_before ? kBufError : kOk;
}

// The dictionary goes through the compressor, which can then refer to it, up to a byte boundary; what
// that writes is not part of the stream.
int Deflate::set_dictionary(const uint8_t* data, size_t size) {
  if (!data || gzip_ || finished_ || (!raw_ && head_done_)) return kStreamError;
  if (!raw_) {
    dictionary_check_ = adler32(1, data, size);
    has_dictionary_ = true;
  }
  const size_t n = std::min(size, size_t(1) << window_bits_);
  size_t kept = pending_.size();
  if (since_full_) compress(nullptr, 0, TDEFL_FULL_FLUSH);
  if (size_) kept = pending_.size();  // the end of the data before the dictionary
  compress(data + (size - n), n, TDEFL_SYNC_FLUSH);
  pending_.resize(kept);
  return kOk;
}

int Deflate::params(Io& io, int level, int strategy) {
  if (level == -1) level = 6;
  if (level < 0 || level > 9 || strategy < 0 || strategy > 4) return kStreamError;
  if (level == level_ && strategy == strategy_) return kOk;
  if (head_done_) {  // deflate was called
    if (finished_ || (io.in_size && !io.in)) return kStreamError;
    while (io.in_size) feed(io);
  }
  if (since_full_) {
    // A full flush leaves the matcher empty: another one can take over. Before the first deflate
    // there is only a dictionary to forget, and nothing to write.
    const size_t kept = pending_.size();
    compress(nullptr, 0, TDEFL_FULL_FLUSH);
    if (!head_done_) pending_.resize(kept);
  }
  level_ = level, strategy_ = strategy;
  // The fields tdefl_init derives from its flags; the rest of its state goes on.
  const unsigned flags = tdefl_flags();
  tdefl_->m_flags = flags;
  tdefl_->m_max_probes[0] = 1 + ((flags & 0xFFF) + 2) / 3;
  tdefl_->m_max_probes[1] = 1 + (((flags & 0xFFF) >> 2) + 2) / 3;
  tdefl_->m_greedy_parsing = (flags & TDEFL_GREEDY_PARSING_FLAG) != 0;
  if (io.out) drain(io);
  return kOk;
}

// The most one deflate(Z_FINISH) of `size` bytes can write: miniz's bound, and for a small window the
// two block headers of each full flush.
uint64_t Deflate::bound(uint64_t size) const {
  const uint64_t blocks = size / (31 * 1024) + 1;
  uint64_t n = std::max<uint64_t>(128 + size * 110 / 100, 128 + size + blocks * 5);
  if (window_bits_ < 15) n += ((size >> window_bits_) + 1) * 16;
  if (gzip_ && header_) {
    if (header_->extra) n += 2 + (header_->extra_len & 0xffff);
    for (const uint8_t* text : {header_->name, header_->comment}) {
      if (text) n += std::strlen(reinterpret_cast<const char*>(text)) + 1;
    }
    if (header_->hcrc) n += 2;
  }
  return n + 18;
}

std::unique_ptr<Deflate> Deflate::clone() const {
  auto to = std::make_unique<Deflate>();
  to->window_bits_ = window_bits_, to->level_ = level_, to->strategy_ = strategy_;
  to->raw_ = raw_, to->gzip_ = gzip_, to->head_done_ = head_done_, to->finished_ = finished_;
  to->has_dictionary_ = has_dictionary_;
  to->check_ = check_, to->dictionary_check_ = dictionary_check_;
  to->size_ = size_, to->since_full_ = since_full_, to->flushed_ = flushed_;
  to->pending_ = pending_, to->pending_pos_ = pending_pos_;
  to->header_ = header_;
  if (tdefl_) {
    to->tdefl_ = std::make_unique<tdefl_compressor>(*tdefl_);
    // Its pointers into itself, and the one to this object.
    tdefl_compressor& c = *to->tdefl_;
    const auto from = reinterpret_cast<uintptr_t>(tdefl_.get());
    for (mz_uint8** p : {&c.m_pLZ_code_buf, &c.m_pLZ_flags, &c.m_pOutput_buf, &c.m_pOutput_buf_end}) {
      const uintptr_t offset = reinterpret_cast<uintptr_t>(*p) - from;
      if (offset < sizeof c) *p = reinterpret_cast<mz_uint8*>(&c) + offset;
    }
    c.m_pPut_buf_user = to.get();
  }
  return to;
}

size_t Deflate::dictionary(uint8_t* to) const {
  const size_t end = size_t(tdefl_->m_lookahead_pos) + tdefl_->m_lookahead_size;
  const size_t n = std::min<size_t>(size_t(tdefl_->m_dict_size) + tdefl_->m_lookahead_size, size_t(1) << window_bits_);
  for (size_t i = 0; to && i < n; ++i) to[i] = tdefl_->m_dict[(end - n + i) & TDEFL_LZ_DICT_SIZE_MASK];
  return n;
}

// Bits in front of what is not written yet; the bytes they complete are.
int Deflate::prime(int bits, int value) {
  if (bits < 0 || bits > 16) return kBufError;
  tdefl_->m_bit_buffer |= (unsigned(value) & ((1u << bits) - 1)) << tdefl_->m_bits_in;
  for (tdefl_->m_bits_in += unsigned(bits); tdefl_->m_bits_in >= 8; tdefl_->m_bits_in -= 8) {
    pending_.push_back(uint8_t(tdefl_->m_bit_buffer));
    tdefl_->m_bit_buffer >>= 8;
  }
  return kOk;
}

// deflateTune's max_chain, the only one of its parameters that tdefl has.
void Deflate::tune(int max_chain) {
  const unsigned chain = std::min(unsigned(std::max(max_chain, 0)), 0xFFFu);
  tdefl_->m_max_probes[0] = 1 + (chain + 2) / 3;
  tdefl_->m_max_probes[1] = 1 + ((chain >> 2) + 2) / 3;
}

bool Deflate::set_header(const GzHeader* header) {
  if (!gzip_) return false;
  header_ = header;
  return true;
}

}  // namespace aa::bionic::zlib
