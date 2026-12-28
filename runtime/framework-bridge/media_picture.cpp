#include "framework-bridge/media_picture.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace aa::bridge::media {

namespace {

// Rows of samples of 8 bits, or of more in 16.
template <typename Sample>
struct Rows {
  const uint8_t* at;
  ptrdiff_t stride;
  Sample get(int32_t x, int32_t y) const {
    Sample v;
    std::memcpy(&v, at + y * stride + ptrdiff_t(x) * ptrdiff_t(sizeof(Sample)), sizeof v);
    return v;
  }
};

uint8_t to_8_bits(uint8_t v, int32_t) { return v; }
uint8_t to_8_bits(uint16_t v, int32_t depth) { return uint8_t(std::min(v >> (depth - 8), 255)); }

template <typename Sample>
void copy_plane(Rows<Sample> in, int32_t width, int32_t height, int32_t depth, uint8_t* out) {
  for (int32_t y = 0; y < height; ++y, out += width) {
    if constexpr (sizeof(Sample) == 1) {
      std::memcpy(out, in.at + y * in.stride, size_t(width));
    } else {
      for (int32_t x = 0; x < width; ++x) out[x] = to_8_bits(in.get(x, y), depth);
    }
  }
}

// One axis of ScalePlane's bilinear filter from `from` samples down to half of them, rounded up:
// where output sample `i` lies between two input samples, in 16.16.
struct Axis {
  int32_t from, to;
  int64_t step() const { return (int64_t(from) << 16) / to; }  // FixedDiv
  int64_t at(int32_t i) const {
    if (from == 1) return 0;
    return std::min(step() / 2 - 32768 + i * step(), (int64_t(from) - 1) << 16);
  }
};

// InterpolateRow_C: between two rows, by 256ths.
template <typename Sample>
int32_t between_rows(Rows<Sample> in, int32_t x, int32_t y, int32_t fraction) {
  const int32_t a = in.get(x, y);
  if (fraction == 0) return a;
  return (a * (256 - fraction) + in.get(x, y + 1) * fraction + 128) >> 8;
}

// A chroma plane of 4:2:2 (`wide` false) or 4:4:4 at half its size: I422ToI420 and I444ToI420, or
// I210ToI420 and I410ToI010 for more bits.
template <typename Sample>
void halve_plane(Rows<Sample> in, int32_t width, int32_t height, bool wide, int32_t depth, uint8_t* out) {
  const Axis down{height, (height + 1) / 2}, across{width, wide ? (width + 1) / 2 : width};
  if (wide && width % 2 == 0 && height % 2 == 0) {  // ScalePlaneDown2: the average of four
    for (int32_t y = 0; y < down.to; ++y) {
      for (int32_t x = 0; x < across.to; ++x) {
        const int32_t sum = in.get(2 * x, 2 * y) + in.get(2 * x + 1, 2 * y) + in.get(2 * x, 2 * y + 1) + in.get(2 * x + 1, 2 * y + 1);
        *out++ = to_8_bits(Sample((sum + 2) >> 2), depth);
      }
    }
    return;
  }
  for (int32_t y = 0; y < down.to; ++y) {
    const int64_t v = down.at(y);
    const auto row = int32_t(v >> 16), below = int32_t(v >> 8 & 255);
    for (int32_t x = 0; x < across.to; ++x) {
      if (!wide || width == 1) {
        *out++ = to_8_bits(Sample(between_rows(in, x, row, below)), depth);
        continue;
      }
      const int64_t h = across.at(x);
      const auto column = int32_t(h >> 16);
      const int32_t a = between_rows(in, column, row, below), b = between_rows(in, std::min(column + 1, width - 1), row, below);
      *out++ = to_8_bits(Sample(a + int32_t(((h & 0xffff) * (b - a) + 0x8000) >> 16)), depth);  // BLENDER
    }
  }
}

template <typename Sample>
void pack(const PictureView& p, uint8_t* out) {
  const int32_t w = p.width, h = p.height, cw = (w + 1) / 2, ch = (h + 1) / 2;
  const auto rows = [&](int plane) { return Rows<Sample>{p.planes[plane], p.strides[plane]}; };
  copy_plane(rows(0), w, h, p.depth, out);
  out += size_t(w) * size_t(h);
  for (int plane = 1; plane <= 2; ++plane, out += size_t(cw) * size_t(ch)) {
    switch (p.chroma) {
      case Chroma::k400: std::memset(out, 128, size_t(cw) * size_t(ch)); break;
      case Chroma::k420: copy_plane(rows(plane), cw, ch, p.depth, out); break;
      case Chroma::k422: halve_plane(rows(plane), cw, h, false, p.depth, out); break;
      case Chroma::k444: halve_plane(rows(plane), w, h, true, p.depth, out); break;
    }
  }
}

}  // namespace

std::vector<uint8_t> pack_picture(const PictureView& p, int32_t color_format) {
  const size_t luma = size_t(p.width) * size_t(p.height), chroma = size_t((p.width + 1) / 2) * size_t((p.height + 1) / 2);
  std::vector<uint8_t> out(luma + 2 * chroma);
  if (p.depth > 8) pack<uint16_t>(p, out.data());
  else pack<uint8_t>(p, out.data());
  if (color_format == kColorYUV420SemiPlanar) {
    const std::vector<uint8_t> apart(out.begin() + ptrdiff_t(luma), out.end());
    uint8_t* uv = out.data() + luma;
    for (size_t i = 0; i < chroma; ++i) uv[2 * i] = apart[i], uv[2 * i + 1] = apart[chroma + i];
  }
  return out;
}

PlatformColors platform_colors(int primaries, int transfer, int matrix, bool full_range) {
  PlatformColors out;
  out.range = full_range ? 1 : 2;
  const bool bt709 = matrix == 1, bt601 = matrix == 5 || matrix == 6, smpte240 = matrix == 7, bt2020 = matrix == 9;
  switch (primaries) {
    case 1: out.standard = bt709 ? 1 : 0; break;
    case 4: out.standard = matrix == 4 ? 8 : 0; break;
    case 5: out.standard = bt601 ? 2 : bt709 ? 3 : 0; break;
    case 6:
    case 7: out.standard = bt601 ? 4 : smpte240 ? 5 : 0; break;
    case 8: out.standard = bt2020 ? 9 : 0; break;
    case 9: out.standard = bt2020 ? 6 : matrix == 10 ? 7 : 0; break;
    case 12: out.standard = bt601 ? 10 : 0; break;
    default: break;
  }
  switch (transfer) {
    case 1: case 6: case 14: case 15: out.transfer = 3; break;  // SMPTE 170M
    case 4: out.transfer = 4; break;
    case 5: out.transfer = 5; break;
    case 8: out.transfer = 1; break;
    case 13: out.transfer = 2; break;
    case 16: out.transfer = 6; break;  // ST 2084
    case 18: out.transfer = 7; break;  // HLG
    default: break;
  }
  return out;
}

PictureDecoder::PictureDecoder(const CodecConfig& config) : config_(config) { format_ = PictureDecoder::initial_format(); }

int32_t PictureDecoder::output_color() const {
  if (config_.color_format == kColorYUV420SemiPlanar || config_.color_format == kColorYUV420Flexible) return config_.color_format;
  return kColorYUV420Planar;
}

OutputFormat PictureDecoder::initial_format() const {
  OutputFormat f;
  f.audio = false;
  f.width = f.stride = config_.width;
  f.height = f.slice_height = config_.height;
  f.color_format = output_color();
  return f;
}

void PictureDecoder::set_colors(int primaries, int transfer, int matrix, bool full_range) {
  PlatformColors colors;
  if (primaries != 2 || transfer != 2 || matrix != 2 || full_range) {
    colors = platform_colors(primaries, transfer, matrix, full_range);
  }
  if (colors.standard == format_.color_standard && colors.range == format_.color_range && colors.transfer == format_.color_transfer) return;
  format_.color_standard = colors.standard;
  format_.color_range = colors.range;
  format_.color_transfer = colors.transfer;
  format_reported_ = false;
}

uint32_t PictureDecoder::begin(int64_t pts_us) {
  waiting_[next_index_] = pts_us;
  return next_index_++;
}

bool PictureDecoder::finish(uint32_t index, const PictureView& picture, std::deque<DecodedBuffer>& out) {
  const auto input = waiting_.find(index);
  if (input == waiting_.end()) return false;
  if (!format_reported_ || format_.width != picture.width || format_.height != picture.height) {
    format_.width = format_.stride = picture.width;
    format_.height = format_.slice_height = picture.height;
    format_reported_ = true;
    DecodedBuffer change;
    change.format_change = true;
    change.format = format_;
    out.push_back(std::move(change));
  }
  DecodedBuffer frame;
  frame.pts_us = input->second;
  frame.data = pack_picture(picture, format_.color_format);
  out.push_back(std::move(frame));
  waiting_.erase(input);
  last_out_ = index;
  return true;
}

void PictureDecoder::end(uint32_t index, int64_t pts_us, std::deque<DecodedBuffer>& out) {
  if (last_out_ == index && !out.empty() && !out.back().format_change) {
    out.back().eos = true;
  } else {
    DecodedBuffer end;
    end.eos = true;
    end.pts_us = pts_us;
    out.push_back(std::move(end));
  }
  waiting_.clear();
}

}  // namespace aa::bridge::media
