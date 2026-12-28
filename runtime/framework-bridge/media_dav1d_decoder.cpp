#include "framework-bridge/media_dav1d.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <span>
#include <string>
#include <thread>

#include "dav1d/dav1d.h"
#include "framework-bridge/media_picture.h"

namespace aa::bridge::media {

namespace {

constexpr int kOutputDelay = 4;  // C2SoftDav1dDec's; 1 in its low latency mode

class Dav1dDecoder final : public PictureDecoder {
 public:
  explicit Dav1dDecoder(const CodecConfig& config) : PictureDecoder(config) {}
  ~Dav1dDecoder() override { dav1d_close(&dav1d_); }  // nothing when it is not open

  bool init() {
    Dav1dSettings settings;
    dav1d_default_settings(&settings);
    settings.all_layers = 0;
    settings.n_threads = std::clamp(int(std::thread::hardware_concurrency()) / 2, 1, DAV1D_MAX_THREADS);
    settings.max_frame_delay = kOutputDelay;
    // Behind the check of the first sequence header of a unit: another one in the same unit.
    settings.frame_size_limit = unsigned(kMostPictureSide) * unsigned(kMostPictureSide);
    settings.logger = {};
    return dav1d_open(&dav1d_, &settings) == 0;
  }

  bool queue(std::span<const uint8_t> data, int64_t pts_us, uint32_t flags, std::deque<DecodedBuffer>& out,
             std::string* error) override {
    if (failed_ || ended_) {
      if (error) *error = failed_ ? "AV1 : le flux est en erreur" : "AV1 : données après la fin du flux";
      return false;
    }
    if (flags & kFlagCodecConfig) return true;
    const uint32_t index = begin(pts_us);
    if (data.empty()) {
      if (!(flags & kFlagEndOfStream)) forget(index);
    } else if (!decode(data, index, out, error)) {
      return false;
    }
    if (flags & kFlagEndOfStream) {
      while (take_picture(out)) {
      }
      if (too_large_) return fail("taille d'image non prise en charge", error);
      end(index, pts_us, out);
      ended_ = true;
    }
    return true;
  }

  void flush() override {
    Dav1dPicture picture = {};
    while (dav1d_get_picture(dav1d_, &picture) == 0) dav1d_picture_unref(&picture);
    dav1d_flush(dav1d_);
    forget_all();
    failed_ = ended_ = too_large_ = false;
  }

 private:
  bool fail(const std::string& why, std::string* error) {
    failed_ = true;
    if (error) *error = "AV1 : " + why;
    return false;
  }

  bool decode(std::span<const uint8_t> data, uint32_t index, std::deque<DecodedBuffer>& out, std::string* error) {
    Dav1dSequenceHeader header;
    if (dav1d_parse_sequence_header(&header, data.data(), data.size()) == 0 &&
        (header.max_width != width_ || header.max_height != height_)) {
      while (take_picture(out)) {
      }
      width_ = header.max_width, height_ = header.max_height;
      if (!picture_size_allowed(width_, height_)) return fail("taille d'image non prise en charge", error);
    }
    static constexpr uint8_t kDelimiter[] = {0x12, 0};  // a temporal delimiter OBU
    const size_t lead = (data[0] >> 3 & 15) == DAV1D_OBU_TD ? 0 : sizeof kDelimiter;
    Dav1dData unit = {};
    uint8_t* bytes = dav1d_data_create(&unit, data.size() + lead);
    if (!bytes) return fail("mémoire insuffisante", error);
    std::memcpy(bytes, kDelimiter, lead);
    std::memcpy(bytes + lead, data.data(), data.size());
    unit.m.timestamp = index;
    int result;
    do {
      result = dav1d_send_data(dav1d_, &unit);
      if (result < 0 && result != DAV1D_ERR(EAGAIN)) break;
      const bool taken = take_picture(out);
      // It takes no more and gives no more: never expected, but this must end.
      if (result == DAV1D_ERR(EAGAIN) && !taken && ++stuck_ > kMostStuck) break;
      if (taken || result == 0) stuck_ = 0;
    } while (result == DAV1D_ERR(EAGAIN) && !too_large_);
    if (unit.sz > 0) dav1d_data_unref(&unit);
    if (too_large_) return fail("taille d'image non prise en charge", error);
    // EINVAL is a broken unit: the next ones may be fine.
    if (result != 0 && result != DAV1D_ERR(EINVAL)) return fail(std::string("décodage impossible (") + std::strerror(DAV1D_ERR(result)) + ")", error);
    return true;
  }

  // The next picture dav1d has ready; false when there is none, or it could not be decoded.
  bool take_picture(std::deque<DecodedBuffer>& out) {
    Dav1dPicture p = {};
    if (dav1d_get_picture(dav1d_, &p) != 0) return false;
    width_ = p.p.w, height_ = p.p.h;
    if (!picture_size_allowed(width_, height_)) {
      too_large_ = true;
      dav1d_picture_unref(&p);
      return false;
    }
    set_colors(p.seq_hdr->pri, p.seq_hdr->trc, p.seq_hdr->mtrx, p.seq_hdr->color_range != 0);
    PictureView picture;
    picture.width = p.p.w;
    picture.height = p.p.h;
    picture.depth = p.p.bpc;
    picture.chroma = p.p.layout == DAV1D_PIXEL_LAYOUT_I400   ? Chroma::k400
                     : p.p.layout == DAV1D_PIXEL_LAYOUT_I422 ? Chroma::k422
                     : p.p.layout == DAV1D_PIXEL_LAYOUT_I444 ? Chroma::k444
                                                             : Chroma::k420;
    for (int i = 0; i < 3; ++i) {
      picture.planes[i] = static_cast<const uint8_t*>(p.data[i]);
      picture.strides[i] = p.stride[i > 0];
    }
    finish(uint32_t(p.m.timestamp), picture, out);
    dav1d_picture_unref(&p);
    return true;
  }

  static constexpr int kMostStuck = 64;

  Dav1dContext* dav1d_ = nullptr;
  int32_t width_ = 0, height_ = 0;
  int stuck_ = 0;
  bool failed_ = false, ended_ = false, too_large_ = false;
};

}  // namespace

std::unique_ptr<Decoder> create_dav1d_decoder(const CodecConfig& config) {
  auto decoder = std::make_unique<Dav1dDecoder>(config);
  if (!decoder->init()) return nullptr;
  return decoder;
}

}  // namespace aa::bridge::media
