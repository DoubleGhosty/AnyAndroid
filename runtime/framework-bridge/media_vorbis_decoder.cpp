// C2SoftVorbisDec (media_vorbis.h).
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/media_tremolo.h"
#include "framework-bridge/media_vorbis.h"

namespace aa::bridge::media {

namespace {

class VorbisDecoder final : public Decoder {
 public:
  explicit VorbisDecoder(const CodecConfig& config) : headers_{config.csd0, config.csd1} {
    // The component's parameters keep their default for a value they do not allow.
    format_.sample_rate = rate_allowed(config.sample_rate) ? config.sample_rate : 48000;
    format_.channels = channels_allowed(config.channels) ? config.channels : 1;
  }
  ~VorbisDecoder() override {
    if (books_) vorbis_dsp_clear(&synthesis_);  // before the headers it points to
  }

  OutputFormat initial_format() const override { return format_; }

  bool queue(std::span<const uint8_t> data, int64_t pts_us, uint32_t flags, std::deque<DecodedBuffer>& out,
             std::string* error) override {
    if (ended_) return true;  // CCodecBufferChannel ignores what follows the end
    // csd-0 and csd-1 come before the first buffer, as MediaCodec queues them.
    for (std::vector<uint8_t>& header : headers_) {
      const std::vector<uint8_t> bytes = std::exchange(header, {});
      DecodedBuffer none;
      if (!bytes.empty() && !process(bytes, none, error)) return false;
    }
    DecodedBuffer buffer;
    buffer.pts_us = pts_us;
    buffer.eos = ended_ = flags & kFlagEndOfStream;
    if (!data.empty() && !process(data, buffer, error)) return false;
    if (!buffer.data.empty() && !reported_) {
      reported_ = true;
      DecodedBuffer change;
      change.format_change = true;
      change.format = format_;
      out.push_back(std::move(change));
    }
    // A packet without sound (a header, the first one of all) gives no buffer.
    if (!buffer.data.empty() || buffer.eos) out.push_back(std::move(buffer));
    return true;
  }

  void flush() override {
    left_on_page_ = -1;
    ended_ = false;
    if (books_) vorbis_dsp_restart(&synthesis_);  // the headers stay
  }

 private:
  static bool rate_allowed(int64_t rate) { return rate >= 8000 && rate <= 192000; }
  static bool channels_allowed(int32_t channels) { return channels >= 1 && channels <= 8; }

  bool fail(std::string* error, const char* what) {
    failed_ = true;
    if (error) *error = std::string("Vorbis : ") + what;
    return false;
  }

  bool process(std::span<const uint8_t> data, DecodedBuffer& out, std::string* error) {
    if (failed_) return fail(error, "décodeur en erreur");
    if (data.size() > 7 && std::memcmp(data.data() + 1, "vorbis", 6) == 0 && (!known_ || !books_)) {
      const auto body = data.subspan(7);
      if (data[0] == 1) {
        if (!info_.unpack_info(body)) return fail(error, "en-tête d'identification invalide");
        if (!rate_allowed(info_.sample_rate()) || !channels_allowed(info_.channels())) {
          return fail(error, "fréquence ou nombre de canaux non pris en charge");
        }
        format_.sample_rate = int32_t(info_.sample_rate());
        format_.channels = info_.channels();
        known_ = true;
        return true;
      }
      if (data[0] != 5 || !known_) return fail(error, "en-tête inattendu");
      if (!info_.unpack_books(body)) return fail(error, "en-tête des livres de code invalide");
      vorbis_dsp_init(&synthesis_, info_.get());
      books_ = true;
      return true;
    }
    if (!books_) return fail(error, "en-têtes manquants");
    // NuMediaExtractor's four bytes behind the packet: the samples of its page, or -1.
    if (data.size() < 4) return fail(error, "tampon trop court");
    int32_t on_page = 0;
    std::memcpy(&on_page, data.data() + data.size() - 4, 4);
    if (on_page >= 0) left_on_page_ = on_page;
    PacketReader packet(data.first(data.size() - 4));
    int32_t frames = 0;
    // A packet that cannot be decoded is silent, not an error.
    if (vorbis_dsp_synthesis(&synthesis_, &packet.packet, 1) == 0) {
      frames = vorbis_dsp_pcmout(&synthesis_, nullptr, 0);
      std::vector<int16_t> pcm(size_t(frames) * size_t(format_.channels));
      if (frames > 0) vorbis_dsp_pcmout(&synthesis_, pcm.data(), frames);
      if (left_on_page_ >= 0) {
        frames = std::min(frames, left_on_page_);
        left_on_page_ -= frames;
      }
      out.data.resize(size_t(frames) * size_t(format_.channels) * 2);
      if (!out.data.empty()) std::memcpy(out.data.data(), pcm.data(), out.data.size());
    }
    return true;
  }

  std::vector<uint8_t> headers_[2];
  VorbisInfo info_;
  vorbis_dsp_state synthesis_{};
  OutputFormat format_;
  bool known_ = false, books_ = false;  // the headers unpacked
  bool reported_ = false;
  bool failed_ = false;
  bool ended_ = false;
  int32_t left_on_page_ = -1;
};

}  // namespace

std::unique_ptr<Decoder> create_vorbis_decoder(const CodecConfig& config) { return std::make_unique<VorbisDecoder>(config); }

}  // namespace aa::bridge::media
