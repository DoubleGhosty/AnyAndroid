#include "framework-bridge/media_vpx.h"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <memory>
#include <span>
#include <string>
#include <thread>

#include "framework-bridge/media_picture.h"
#include "vpx/vp8dx.h"
#include "vpx/vpx_decoder.h"

namespace aa::bridge::media {

namespace {

class VpxDecoder final : public PictureDecoder {
 public:
  explicit VpxDecoder(const CodecConfig& config) : PictureDecoder(config), vp9_(config.mime == "video/x-vnd.on2.vp9") {}
  ~VpxDecoder() override {
    if (open_) vpx_codec_destroy(&codec_);
  }

  bool init() {
    vpx_codec_dec_cfg_t cfg = {};
    cfg.threads = std::max(1u, std::thread::hardware_concurrency());
    open_ = vpx_codec_dec_init(&codec_, algorithm(), &cfg, 0) == VPX_CODEC_OK;
    return open_;
  }

  bool queue(std::span<const uint8_t> data, int64_t pts_us, uint32_t flags, std::deque<DecodedBuffer>& out,
             std::string* error) override {
    if (!vp9_ && !config_sent_) {
      config_sent_ = true;
      for (const auto* csd : {&config_.csd0, &config_.csd1, &config_.csd2}) {
        if (!csd->empty() && !queue(*csd, 0, kFlagCodecConfig, out, error)) return false;
      }
    }
    if (failed_ || ended_) {
      if (error) *error = name() + (failed_ ? " : le flux est en erreur" : " : données après la fin du flux");
      return false;
    }
    if (vp9_ && (flags & kFlagCodecConfig)) return true;
    const uint32_t index = begin(pts_us);
    if (!data.empty() && !decode(data, error)) return false;
    // One frame decoded gives one picture: the loop of the end of the stream finds nothing more.
    vpx_codec_iter_t iter = nullptr;
    if (const vpx_image_t* image = vpx_codec_get_frame(&codec_, &iter)) {
      PictureView picture;
      picture.width = int32_t(image->d_w);
      picture.height = int32_t(image->d_h);
      picture.depth = image->fmt == VPX_IMG_FMT_I42016 ? int32_t(image->bit_depth) : 8;
      for (int i = 0; i < 3; ++i) picture.planes[i] = image->planes[i], picture.strides[i] = image->stride[i];
      if (!picture_size_allowed(image->d_w, image->d_h)) return fail("taille d'image non prise en charge", error);
      if (image->fmt != VPX_IMG_FMT_I420 && image->fmt != VPX_IMG_FMT_I42016) {
        return fail("format d'image non pris en charge (seul le 4:2:0 l'est)", error);
      }
      finish(index, picture, out);
    } else {
      forget(index);
    }
    if (flags & kFlagEndOfStream) {
      end(index, pts_us, out);
      ended_ = true;
    }
    return true;
  }

  void flush() override {
    vpx_codec_iter_t iter = nullptr;
    while (vpx_codec_get_frame(&codec_, &iter)) {
    }
    forget_all();
    failed_ = ended_ = false;
  }

 private:
  vpx_codec_iface_t* algorithm() const { return vp9_ ? vpx_codec_vp9_dx() : vpx_codec_vp8_dx(); }
  std::string name() const { return vp9_ ? "VP9" : "VP8"; }

  bool fail(const std::string& why, std::string* error) {
    failed_ = true;
    if (error) *error = name() + " : " + why;
    return false;
  }

  bool decode(std::span<const uint8_t> data, std::string* error) {
    // libvpx only bounds VP9's sizes (CONFIG_SIZE_LIMIT): a VP8 key frame's is looked at before its
    // buffers are allocated, rather than after as the component does.
    vpx_codec_stream_info_t info = {};
    info.sz = sizeof info;
    if (!vp9_ && vpx_codec_peek_stream_info(algorithm(), data.data(), unsigned(data.size()), &info) == VPX_CODEC_OK && info.is_kf &&
        !picture_size_allowed(info.w, info.h)) {
      return fail("taille d'image non prise en charge", error);
    }
    const vpx_codec_err_t result = vpx_codec_decode(&codec_, data.data(), unsigned(data.size()), nullptr, 0);
    if (result != VPX_CODEC_OK) return fail(std::string("image indécodable (") + vpx_codec_err_to_string(result) + ")", error);
    return true;
  }

  vpx_codec_ctx_t codec_ = {};
  bool open_ = false;
  const bool vp9_;
  bool config_sent_ = false;
  bool failed_ = false, ended_ = false;
};

}  // namespace

std::unique_ptr<Decoder> create_vpx_decoder(const CodecConfig& config) {
  auto decoder = std::make_unique<VpxDecoder>(config);
  if (!decoder->init()) return nullptr;
  return decoder;
}

}  // namespace aa::bridge::media
