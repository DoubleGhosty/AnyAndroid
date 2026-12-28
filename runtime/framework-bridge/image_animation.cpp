// See image_animation.h.
#include "framework-bridge/image_animation.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "include/codec/SkAndroidCodec.h"
#include "include/codec/SkCodec.h"
#include "include/codec/SkCodecAnimation.h"
#include "include/codec/SkEncodedImageFormat.h"
#include "include/codec/SkEncodedOrigin.h"
#include "include/codec/SkGifDecoder.h"
#include "include/codec/SkWebpDecoder.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkData.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPixmap.h"
#include "include/core/SkRect.h"
#include "include/core/SkSize.h"
#include "include/core/SkStream.h"
#include "include/encode/SkWebpEncoder.h"
#include "modules/skcms/skcms.h"

namespace aa::bridge {

static_assert(int(CodecResult::kSuccess) == int(SkCodec::kSuccess));
static_assert(int(CodecResult::kErrorInInput) == int(SkCodec::kErrorInInput));
static_assert(int(CodecResult::kInvalidInput) == int(SkCodec::kInvalidInput));
static_assert(int(CodecResult::kOutOfMemory) == int(SkCodec::kOutOfMemory));
static_assert(int(EncodedImage::Disposal::kKeep) == int(SkCodecAnimation::DisposalMethod::kKeep));
static_assert(int(EncodedImage::Disposal::kRestorePrevious) == int(SkCodecAnimation::DisposalMethod::kRestorePrevious));
static_assert(EncodedImage::kNoFrame == SkCodec::kNoFrame);
static_assert(EncodedImage::kRepeatForever == SkCodec::kRepetitionCountInfinite);

namespace {

CodecResult result_of(SkCodec::Result result) { return CodecResult(int(result)); }

SkIRect rect_of(const EncodedImage::Rect& r) { return SkIRect::MakeLTRB(r.left, r.top, r.right, r.bottom); }

// Never opaque: a later image may be transparent where the first is not, and the pixels are the same.
SkImageInfo rgba_info(EncodedImage::Size size, EncodedImage::Alpha alpha) {
  return SkImageInfo::Make(size.width, size.height, kRGBA_8888_SkColorType,
                           alpha == EncodedImage::Alpha::kPremultiplied ? kPremul_SkAlphaType : kUnpremul_SkAlphaType,
                           SkColorSpace::MakeSRGB());
}

// Bitmap::computeAllocationSize refuses more. The decoders also allocate the whole canvas to
// reduce it, so this is asked of the canvas too, before anything is allocated.
bool too_large(EncodedImage::Size size) { return int64_t(size.width) * size.height > INT32_MAX / 4; }

}  // namespace

const char* codec_result_text(CodecResult result) { return SkCodec::ResultToString(SkCodec::Result(int(result))); }

EncodedImage::EncodedImage(std::unique_ptr<SkAndroidCodec> codec) : codec_(std::move(codec)) {}
EncodedImage::~EncodedImage() = default;

bool EncodedImage::recognizes(const uint8_t* data, size_t size) {
  return SkGifDecoder::IsGif(data, size) || SkWebpDecoder::IsWebp(data, size);
}

std::unique_ptr<EncodedImage> EncodedImage::open(const uint8_t* data, size_t size, CodecResult* result) {
  SkCodec::Result why = SkCodec::kUnimplemented;
  std::unique_ptr<SkAndroidCodec> codec;
  if (recognizes(data, size)) {
    codec = SkAndroidCodec::MakeFromCodec(
        SkCodec::MakeFromStream(SkMemoryStream::Make(SkData::MakeWithCopy(data, size)), &why));
  }
  if (result) *result = result_of(why);
  if (!codec) return nullptr;
  return std::unique_ptr<EncodedImage>(new EncodedImage(std::move(codec)));
}

EncodedImage::Format EncodedImage::format() const {
  return codec_->getEncodedFormat() == SkEncodedImageFormat::kGIF ? Format::kGif : Format::kWebp;
}

const char* EncodedImage::mime() const { return format() == Format::kGif ? "image/gif" : "image/webp"; }

EncodedImage::Size EncodedImage::size() const {
  const SkISize size = codec_->codec()->dimensions();
  return {size.width(), size.height()};
}

int32_t EncodedImage::origin() const { return int32_t(codec_->codec()->getOrigin()); }
bool EncodedImage::opaque() const { return codec_->getInfo().isOpaque(); }
int32_t EncodedImage::frame_count() { return codec_->codec()->getFrameCount(); }
int32_t EncodedImage::repetition_count() { return codec_->codec()->getRepetitionCount(); }

bool EncodedImage::frame(int32_t index, Frame& out) {
  SkCodec::FrameInfo info;
  const int32_t count = frame_count();
  if (index < 0 || index >= count) return false;
  if (!codec_->codec()->getFrameInfo(index, &info)) {
    if (count != 1) return false;
    // SkWebpCodec keeps no FrameInfo for a still image: SkAnimatedImage::decodeNextFrame's.
    out = Frame{};
    out.rect = {0, 0, size().width, size().height};
    out.has_alpha = out.alpha_within_rect = !opaque();
    return true;
  }
  out.duration_ms = info.fDuration;
  out.required = info.fRequiredFrame;
  out.rect = {info.fFrameRect.left(), info.fFrameRect.top(), info.fFrameRect.right(), info.fFrameRect.bottom()};
  out.disposal = Disposal(int(info.fDisposalMethod));
  out.blend = info.fBlend == SkCodecAnimation::Blend::kSrc ? Blend::kSource : Blend::kSourceOver;
  out.has_alpha = info.fAlphaType != kOpaque_SkAlphaType;
  out.alpha_within_rect = info.fHasAlphaWithinBounds;
  out.complete = info.fFullyReceived;
  return true;
}

EncodedImage::Size EncodedImage::sampled_size(int32_t sample) const {
  const SkISize size = codec_->getSampledDimensions(sample);
  return {size.width(), size.height()};
}

EncodedImage::Size EncodedImage::size_to_decode(Size wanted) const {
  SkISize size = SkISize::Make(wanted.width, wanted.height);
  codec_->computeSampleSize(&size);
  return {size.width(), size.height()};
}

CodecResult EncodedImage::decode(int32_t index, Size size, Alpha alpha, void* pixels, size_t row_bytes,
                                 int32_t prior) {
  if (index < 0) return CodecResult::kInvalidParameters;
  if (size.width < 1 || size.height < 1) return CodecResult::kInvalidScale;
  if (too_large(this->size()) || too_large(size)) return CodecResult::kOutOfMemory;
  // SkCodec decodes the images a frame depends on by calling itself: a file with thousands of
  // them would exhaust the stack. They are given to it one by one, each on the one before.
  std::vector<int32_t> chain{index};
  SkCodec::FrameInfo info;
  SkCodec* codec = codec_->codec();
  if (index > 0) {
    if (index >= codec->getFrameCount()) return CodecResult::kInvalidParameters;
    if (prior == kNoFrame) {
      while (chain.back() > 0 && codec->getFrameInfo(chain.back(), &info) && info.fRequiredFrame != SkCodec::kNoFrame) {
        chain.push_back(info.fRequiredFrame);
      }
    }
  }
  const SkImageInfo to = rgba_info(size, alpha);
  while (!chain.empty()) {
    const CodecResult result = decode_as(to, chain.back(), pixels, row_bytes, prior);
    if (result != CodecResult::kSuccess) return result;
    prior = chain.back();
    chain.pop_back();
  }
  return CodecResult::kSuccess;
}

CodecResult EncodedImage::decode_as(const SkImageInfo& info, int32_t index, void* pixels, size_t row_bytes, int32_t prior) {
  if (too_large(size()) || too_large({info.width(), info.height()})) return CodecResult::kOutOfMemory;
  SkAndroidCodec::AndroidOptions options;
  options.fFrameIndex = index;
  options.fPriorFrame = prior;
  return result_of(codec_->getAndroidPixels(info, pixels, row_bytes, &options));
}

sk_sp<SkColorSpace> EncodedImage::color_space() const {
  const skcms_ICCProfile* profile = codec_->getICCProfile();
  if (!profile) return SkColorSpace::MakeSRGB();
  if (profile->has_CICP) return codec_->computeOutputColorSpace(kN32_SkColorType);
  return SkColorSpace::Make(*profile);
}

bool EncodedImage::readable_region(Rect& region) const {
  SkIRect r = rect_of(region);
  if (!codec_->getSupportedSubset(&r)) return false;
  region = {r.left(), r.top(), r.right(), r.bottom()};
  return true;
}

EncodedImage::Size EncodedImage::sampled_region_size(int32_t sample, const Rect& region) const {
  const SkISize size = codec_->getSampledSubsetDimensions(sample, rect_of(region));
  return {size.width(), size.height()};
}

CodecResult EncodedImage::decode_region(const Rect& region, Size size, Alpha alpha, void* pixels, size_t row_bytes) {
  if (size.width < 1 || size.height < 1) return CodecResult::kInvalidScale;
  if (too_large(this->size()) || too_large(size)) return CodecResult::kOutOfMemory;
  SkIRect subset = rect_of(region);
  SkAndroidCodec::AndroidOptions options;
  options.fSubset = &subset;
  return result_of(codec_->getAndroidPixels(rgba_info(size, alpha), pixels, row_bytes, &options));
}

std::unique_ptr<SkAndroidCodec> EncodedImage::take_codec() { return std::move(codec_); }

std::vector<uint8_t> encode_webp(const SkPixmap& image, WebpCompression compression, int32_t quality) {
  // WebPEncode refuses larger sides, but only once SkWebpEncoder has copied the pixels.
  constexpr int32_t kMaxSide = 16383;  // WEBP_MAX_DIMENSION
  if (image.width() < 1 || image.height() < 1 || image.width() > kMaxSide || image.height() > kMaxSide) return {};
  if (image.rowBytes() < image.info().minRowBytes()) return {};
  SkWebpEncoder::Options options;
  options.fCompression = compression == WebpCompression::kLossy ? SkWebpEncoder::Compression::kLossy
                                                                : SkWebpEncoder::Compression::kLossless;
  options.fQuality = float(quality);
  const sk_sp<SkData> file = SkWebpEncoder::Encode(image, options);
  if (!file) return {};
  return std::vector<uint8_t>(file->bytes(), file->bytes() + file->size());
}

std::vector<uint8_t> encode_webp(const void* pixels, EncodedImage::Size size, size_t row_bytes, EncodedImage::Alpha alpha,
                                 WebpCompression compression, int32_t quality) {
  if (size.width < 1 || size.height < 1) return {};
  return encode_webp(SkPixmap(rgba_info(size, alpha), pixels, row_bytes), compression, quality);
}

}  // namespace aa::bridge
