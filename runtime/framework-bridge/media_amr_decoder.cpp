// C2SoftAmrDec (media_amr.h).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/media_amr.h"

#include <gsmamr_dec.h>
#include <pvamrwbdecoder.h>

namespace aa::bridge::media {

namespace {

class AmrDecoder final : public Decoder {
 public:
  explicit AmrDecoder(bool wide) : wide_(wide) {
    // The component's only values, whatever the configuration says.
    format_.sample_rate = wide ? 16000 : 8000;
    format_.channels = 1;
  }
  AmrDecoder(const AmrDecoder&) = delete;
  AmrDecoder& operator=(const AmrDecoder&) = delete;
  ~AmrDecoder() override {
    if (!wide_ && handle_) GSMDecodeFrameExit(&handle_);
  }

  bool init() {
    if (!wide_) {
      char id[] = "AMRNBDecoder";
      return GSMInitDecode(&handle_, reinterpret_cast<Word8*>(id)) == 0;
    }
    memory_.reset(std::calloc(1, size_t(pvDecoder_AmrWbMemRequirements())));
    if (!memory_) return false;
    pvDecoder_AmrWb_Init(&handle_, memory_.get(), &scratch_);
    return handle_ != nullptr;
  }

  OutputFormat initial_format() const override { return format_; }

  bool queue(std::span<const uint8_t> data, int64_t pts_us, uint32_t flags, std::deque<DecodedBuffer>& out,
             std::string* error) override {
    if (ended_) return true;  // CCodecBufferChannel ignores what follows the end
    if (failed_) return fail(error, "le décodeur attend un flush après une erreur");
    const bool eos = flags & kFlagEndOfStream;
    DecodedBuffer buffer;
    buffer.pts_us = pts_us;
    buffer.eos = eos;
    if (data.empty()) {
      ended_ = eos;
      if (eos) out.push_back(std::move(buffer));
      return true;
    }

    // calculateNumFrames: the whole frames; what follows the last one is ignored.
    std::vector<uint8_t> sizes;
    for (size_t at = 0; at < data.size();) {
      const size_t size = amr_frame_size(wide_, data[at]);
      if (size == 0) return fail(error, "trame d'un type inconnu");
      if (data.size() - at < size) break;
      sizes.push_back(uint8_t(size));
      at += size;
    }
    if (sizes.empty()) return fail(error, "tampon trop court");
    const size_t samples = wide_ ? 320 : 160;
    // A buffer of the largest size asked can hold nothing but frames of one byte.
    constexpr size_t kMostSamples = size_t(64) << 20;
    if (sizes.size() > kMostSamples / samples) return fail(error, "tampon d'entrée trop grand");
    buffer.data.resize(sizes.size() * samples * 2);
    size_t at = 0;
    uint8_t* to = buffer.data.data();
    for (const size_t size : sizes) {
      int16_t pcm[320] = {};
      if (!(wide_ ? decode_wide(data.subspan(at, size), pcm) : decode_narrow(data.subspan(at, size), pcm))) {
        return fail(error, "trame invalide");
      }
      std::memcpy(to, pcm, samples * 2);
      to += samples * 2;
      at += size;
    }
    ended_ = eos;
    if (!announced_) {
      announced_ = true;
      DecodedBuffer change;
      change.format_change = true;
      change.format = format_;
      out.push_back(std::move(change));
    }
    out.push_back(std::move(buffer));
    return true;
  }

  void flush() override {
    if (wide_) pvDecoder_AmrWb_Reset(handle_, 1);
    else Speech_Decode_Frame_reset(handle_);
    ended_ = failed_ = false;
  }

 private:
  struct Free {
    void operator()(void* p) const { std::free(p); }
  };

  bool fail(std::string* error, const std::string& what) {
    failed_ = true;
    if (error) *error = "AMR : " + what;
    return false;
  }

  bool decode_narrow(std::span<const uint8_t> frame, int16_t* pcm) {
    uint8_t input[32] = {};
    std::copy(frame.begin() + 1, frame.end(), input);
    const int read = AMRDecode(handle_, Frame_Type_3GPP(frame[0] >> 3 & 15), input, pcm, MIME_IETF);
    return read + 1 == int(frame.size());  // the comfort noise of other systems (types 9 to 11) is not decoded
  }

  bool decode_wide(std::span<const uint8_t> frame, int16_t* pcm) {
    int16_t mode = int16_t(frame[0] >> 3 & 15);
    if (mode >= 9) return true;  // comfort noise, speech lost, no data: silence
    uint8_t input[64] = {};
    std::copy(frame.begin() + 1, frame.end(), input);
    int16_t type = 0, count = 0;
    mime_unsorting(input, bits_, &type, &mode, 1, &received_);
    pvDecoder_AmrWb(mode, bits_, pcm, &count, memory_.get(), type, scratch_);
    if (count != 320) return false;
    for (int i = 0; i < 320; ++i) pcm[i] = int16_t(pcm[i] & ~3);  // 14 bits
    return true;
  }

  const bool wide_;
  OutputFormat format_;
  bool announced_ = false, ended_ = false, failed_ = false;
  void* handle_ = nullptr;  // wide band: in memory_
  std::unique_ptr<void, Free> memory_;
  int16_t* scratch_ = nullptr;
  int16_t bits_[477] = {};
  RX_State_wb received_{};
};

}  // namespace

std::unique_ptr<Decoder> create_amr_decoder(const CodecConfig& config) {
  auto decoder = std::make_unique<AmrDecoder>(config.mime == "audio/amr-wb");
  if (!decoder->init()) return nullptr;
  return decoder;
}

}  // namespace aa::bridge::media
