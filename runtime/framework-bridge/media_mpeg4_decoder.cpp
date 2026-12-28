#include "framework-bridge/media_mpeg4.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/media_csd.h"
#include "framework-bridge/media_picture.h"
#include "mp4dec_api.h"

namespace aa::bridge::media {

namespace {

constexpr int32_t align16(int32_t side) { return (side + 15) & ~15; }

// The size in the first video object layer header of `data`, read as DecodeVOLHeader does: the library
// allocates its tables from it, up to 8191x8191, before the component can look at it.
std::optional<std::pair<int32_t, int32_t>> layer_size(std::span<const uint8_t> data) {
  size_t at = 0;
  while (at + 4 <= data.size() && !(data[at] == 0 && data[at + 1] == 0 && data[at + 2] == 1 && (data[at + 3] & 0xf0) == 0x20)) ++at;
  if (at + 4 > data.size()) return std::nullopt;
  BitReader bits(data.subspan(at + 4));
  bits.skip(1 + 8);                                     // random_accessible_vol, video_object_type_indication
  if (bits.get(1)) bits.skip(4 + 3);                    // verid, priority
  if (bits.get(4) == 15) bits.skip(8 + 8);              // extended_PAR
  if (bits.get(1)) {                                    // vol_control_parameters
    bits.skip(2 + 1);                                   // chroma_format, low_delay
    if (bits.get(1)) bits.skip(16 + 16 + 16 + 15 + 16);  // vbv_parameters
  }
  bits.skip(2 + 1);  // shape
  const uint32_t resolution = bits.get(16);
  bits.skip(1);
  if (bits.get(1)) {  // fixed_vop_rate: CalcNumBits(resolution - 1) bits
    size_t n = 1;
    for (uint32_t v = resolution - 1; v >>= 1;) ++n;
    bits.skip(n);
  }
  bits.skip(1);
  const uint32_t width = bits.get(13);
  bits.skip(1);
  return std::pair(int32_t(width), int32_t(bits.get(13)));
}

class Mpeg4Decoder final : public PictureDecoder {
 public:
  explicit Mpeg4Decoder(const CodecConfig& config)
      : PictureDecoder(config), mpeg4_(config.mime == "video/mp4v-es"), most_(mpeg4_ ? 1920 : 352) {
    take_size(config.width, config.height);
  }
  ~Mpeg4Decoder() override { close(); }

  bool queue(std::span<const uint8_t> data, int64_t pts_us, uint32_t flags, std::deque<DecodedBuffer>& out,
             std::string* error) override {
    if (!config_sent_) {
      config_sent_ = true;
      for (const auto* csd : {&config_.csd0, &config_.csd1, &config_.csd2}) {
        if (!csd->empty() && !queue(*csd, 0, kFlagCodecConfig, out, error)) return false;
      }
    }
    if (failed_ || ended_) {
      if (error) *error = name() + (failed_ ? " : le flux est en erreur" : " : données après la fin du flux");
      return false;
    }
    const uint32_t index = begin(pts_us);
    if (!data.empty() && !decode(data, index, flags & kFlagCodecConfig, out, error)) return false;
    forget(index);  // empty, or configuration
    if (flags & kFlagEndOfStream) {
      end(index, pts_us, out);
      ended_ = true;
    }
    return true;
  }

  void flush() override {
    if (open_) PVResetVideoDecoder(&controls_);
    forget_all();
    failed_ = ended_ = false;
  }

 private:
  std::string name() const { return mpeg4_ ? "MPEG-4" : "H.263"; }

  bool fail(const std::string& why, std::string* error) {
    failed_ = true;
    if (error) *error = name() + " : " + why;
    return false;
  }

  void close() {
    if (open_) PVCleanUpVideoDecoder(&controls_);
    open_ = false;
  }

  bool open(std::span<const uint8_t> headers) {
    close();
    uint8_t* data[1] = {headers.empty() ? nullptr : const_cast<uint8_t*>(headers.data())};
    int32_t size = int32_t(headers.size());
    open_ = PVInitVideoDecoder(&controls_, data, &size, 1, most_width_, most_height_, mpeg4_ ? MPEG4_MODE : H263_MODE) == PV_TRUE;
    // The component leaves the new decoder without a reference when the size stays; a stream that then
    // starts by a predicted picture is refused only deep in the library.
    referenced_ = false;
    return open_;
  }

  // SizeSetter and MaxPictureSizeSetter: the largest of the sizes seen, a side out of range or odd left out.
  void take_size(int32_t width, int32_t height) {
    const auto larger = [this](int32_t& most, int32_t side) {
      if (side >= 2 && side <= most_ && side % 2 == 0) most = std::max(most, side);
    };
    larger(most_width_, width);
    larger(most_height_, height);
  }

  // handleResChange, without H.263's new decoder.
  bool size_changed() {
    int32_t width = 0, height = 0;
    PVGetVideoDimensions(&controls_, &width, &height);
    if (width == width_ && height == height_) return false;
    width_ = width;
    height_ = height;
    take_size(width, height);
    for (std::vector<uint8_t>& p : pictures_) p.clear();
    referenced_ = false;
    return true;
  }

  bool decode(std::span<const uint8_t> data, uint32_t index, bool config, std::deque<DecodedBuffer>& out, std::string* error) {
    const bool headers = data.size() >= 4 && data[0] == 0 && data[1] == 0 && data[2] == 1 && data[3] == 0xb0;
    if (headers) close();
    if (!open_) {
      const std::span<const uint8_t> layer = config || headers ? data : std::span<const uint8_t>();
      if (const auto size = mpeg4_ ? layer_size(layer) : std::nullopt;
          size && int64_t(align16(size->first)) * align16(size->second) > int64_t(most_) * most_) {
        return fail("taille d'image non prise en charge", error);
      }
      if (!open(layer)) return fail("en-têtes manquants ou non pris en charge", error);
      if (PVGetDecBitstreamMode(&controls_) != (mpeg4_ ? MPEG4_MODE : H263_MODE)) return fail("flux d'un autre format", error);
      PVSetPostProcType(&controls_, 0);
      size_changed();
    }
    if (config) return true;
    // Twice when an H.263 picture has a new size: its header, then with a new decoder.
    for (;;) {
      const size_t room = size_t(align16(most_width_)) * size_t(align16(most_height_)) * 3 / 2;
      for (std::vector<uint8_t>& p : pictures_) p.resize(room);
      if (room < size_t(controls_.size) * 3 / 2) return fail("taille d'image non prise en charge", error);
      if (!referenced_) PVSetReferenceYUV(&controls_, pictures_[1].data());
      referenced_ = true;

      std::vector<uint8_t>& picture = pictures_[count_ & 1];
      VopHeaderInfo info = {};
      uint32_t time = index, own_time = 1;
      int32_t left = int32_t(data.size());
      uint8_t* bits = const_cast<uint8_t*>(data.data());
      if (PVDecodeVopHeader(&controls_, &bits, &time, &left, &info, &own_time, picture.data()) != PV_TRUE) {
        return fail("en-tête d'image indécodable", error);
      }
      if (size_changed()) {
        if (mpeg4_) return fail("changement de taille sans en-têtes", error);
        if (!open({})) return fail("le décodeur ne redémarre pas", error);
        continue;
      }
      if (PVDecodeVopBody(&controls_, &left) != PV_TRUE) return fail("image indécodable", error);
      if (size_changed()) return fail("changement de taille dans une image", error);

      const int32_t stride = align16(width_), rows = align16(height_);
      PictureView view;
      view.width = width_;
      view.height = height_;
      view.planes[0] = picture.data();
      view.planes[1] = view.planes[0] + ptrdiff_t(stride) * rows;
      view.planes[2] = view.planes[1] + ptrdiff_t(stride / 2) * (rows / 2);
      view.strides[0] = stride;
      view.strides[1] = view.strides[2] = stride / 2;
      finish(index, view, out);
      ++count_;
      return true;
    }
  }

  VideoDecControls controls_ = {};
  bool open_ = false;
  const bool mpeg4_;
  const int32_t most_;                               // kMaxDimension
  int32_t most_width_ = 352, most_height_ = 288;     // C2_PARAMKEY_MAX_PICTURE_SIZE
  int32_t width_ = 0, height_ = 0;
  std::vector<uint8_t> pictures_[2];                 // written by turns: each is the next one's reference
  uint32_t count_ = 0;
  bool referenced_ = false;
  bool config_sent_ = false;
  bool failed_ = false, ended_ = false;
};

}  // namespace

std::unique_ptr<Decoder> create_mpeg4_decoder(const CodecConfig& config) { return std::make_unique<Mpeg4Decoder>(config); }

}  // namespace aa::bridge::media
