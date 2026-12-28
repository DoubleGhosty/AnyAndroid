#include "framework-bridge/media_hevc.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <memory>
#include <new>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "framework-bridge/media_picture.h"

// libhevc's headers, which count on the first.
#include "ihevc_typedefs.h"
#include "ihevcd_cxa.h"

namespace aa::bridge::media {

namespace {

constexpr unsigned kMostCores = 4;  // MAX_NUM_CORES
// A new size, or a new sequence, has the same bytes read again: once or twice in a sound stream.
constexpr int kMostRestarts = 16;

constexpr std::align_val_t kAlignment{128};  // libhevc never asks for more

void* allocate(void*, WORD32 alignment, WORD32 size) {
  if (size < 0 || alignment > WORD32(kAlignment)) return nullptr;
  return ::operator new(size_t(size), kAlignment, std::nothrow);
}

void release(void*, void* at) { ::operator delete(at, kAlignment); }

constexpr int32_t align(int32_t v, int32_t to) { return (v + to - 1) / to * to; }

class HevcDecoder final : public PictureDecoder {
 public:
  explicit HevcDecoder(const CodecConfig& config) : PictureDecoder(config) {}
  ~HevcDecoder() override {
    if (!hevc_) return;
    ihevcd_cxa_delete_ip_t in = {};
    ihevcd_cxa_delete_op_t out = {};
    in.s_ivd_delete_ip_t.u4_size = sizeof in;
    in.s_ivd_delete_ip_t.e_cmd = IVD_CMD_DELETE;
    out.s_ivd_delete_op_t.u4_size = sizeof out;
    call(&in, &out);
  }

  bool init() {
    ihevcd_cxa_create_ip_t in = {};
    ihevcd_cxa_create_op_t out = {};
    in.s_ivd_create_ip_t.u4_size = sizeof in;
    in.s_ivd_create_ip_t.e_cmd = IVD_CMD_CREATE;
    in.s_ivd_create_ip_t.e_output_format = IV_YUV_420P;
    in.s_ivd_create_ip_t.pf_aligned_alloc = allocate;
    in.s_ivd_create_ip_t.pf_aligned_free = release;
    in.u4_keep_threads_active = 1;  // KEEP_THREADS_ACTIVE, by its Android.bp
    out.s_ivd_create_op_t.u4_size = sizeof out;
    if (ihevcd_cxa_api_function(nullptr, &in, &out) != IV_SUCCESS || !out.s_ivd_create_op_t.pv_handle) return false;
    hevc_ = static_cast<iv_obj_t*>(out.s_ivd_create_op_t.pv_handle);
    hevc_->pv_fxns = reinterpret_cast<void*>(&ihevcd_cxa_api_function);
    hevc_->u4_size = sizeof *hevc_;
    set_cores();
    return set_mode(IVD_DECODE_FRAME);
  }

  bool queue(std::span<const uint8_t> data, int64_t pts_us, uint32_t flags, std::deque<DecodedBuffer>& out,
             std::string* error) override {
    if (!config_sent_) {
      config_sent_ = true;
      for (const auto* csd : {&config_.csd0, &config_.csd1, &config_.csd2}) {
        if (!csd->empty() && !queue(*csd, 0, kFlagCodecConfig, out, error)) return false;
      }
    }
    if (failed_ || ended_) {
      if (error) *error = failed_ ? "HEVC : le flux est en erreur" : "HEVC : données après la fin du flux";
      return false;
    }
    const uint32_t index = begin(pts_us);
    bool has_picture = false;
    if (!decode(data, index, has_picture, out, error)) return false;
    if (flags & kFlagEndOfStream) {
      if (!drain(&out)) return fail("fin du flux impossible", error);
      DecodedBuffer end;  // on its own, whatever came before
      end.eos = true;
      end.pts_us = pts_us;
      out.push_back(std::move(end));
      forget_all();
      ended_ = true;
    } else if (!has_picture) {
      forget(index);
    }
    return true;
  }

  void flush() override {
    drain(nullptr);
    forget_all();
    ended_ = false;
  }

 private:
  IV_API_CALL_STATUS_T call(void* in, void* out) { return ihevcd_cxa_api_function(hevc_, in, out); }

  bool fail(const std::string& why, std::string* error) {
    failed_ = true;
    if (error) *error = "HEVC : " + why;
    return false;
  }

  void set_cores() {
    ihevcd_cxa_ctl_set_num_cores_ip_t in = {};
    ihevcd_cxa_ctl_set_num_cores_op_t out = {};
    in.u4_size = sizeof in;
    in.e_cmd = IVD_CMD_VIDEO_CTL;
    in.e_sub_cmd = IVD_CONTROL_API_COMMAND_TYPE_T(IHEVCD_CXA_CMD_CTL_SET_NUM_CORES);
    in.u4_num_cores = std::clamp(std::thread::hardware_concurrency(), 1u, kMostCores);
    out.u4_size = sizeof out;
    call(&in, &out);
  }

  // setParams: the stride of the output, and whether to stop at the headers.
  bool set_mode(IVD_VIDEO_DECODE_MODE_T mode) {
    ihevcd_cxa_ctl_set_config_ip_t in = {};
    ihevcd_cxa_ctl_set_config_op_t out = {};
    ivd_ctl_set_config_ip_t& config = in.s_ivd_ctl_set_config_ip_t;
    config.u4_size = sizeof in;
    config.e_cmd = IVD_CMD_VIDEO_CTL;
    config.e_sub_cmd = IVD_CMD_CTL_SETPARAMS;
    config.u4_disp_wd = UWORD32(stride());
    config.e_frm_skip_mode = IVD_SKIP_NONE;
    config.e_frm_out_mode = IVD_DISPLAY_FRAME_OUT;
    config.e_vid_dec_mode = mode;
    out.s_ivd_ctl_set_config_op_t.u4_size = sizeof out;
    return call(&in, &out) == IV_SUCCESS;
  }

  void reset() {
    ivd_ctl_reset_ip_t in = {};
    ivd_ctl_reset_op_t out = {};
    in.u4_size = sizeof in;
    in.e_cmd = IVD_CMD_VIDEO_CTL;
    in.e_sub_cmd = IVD_CMD_CTL_RESET;
    out.u4_size = sizeof out;
    call(&in, &out);
    set_cores();
    header_seen_ = false;
  }

  int32_t stride() const { return align(width_, 128); }

  // One call of the decoder; without data, for the next picture of a drain.
  ivd_video_decode_op_t step(std::span<const uint8_t> data, uint32_t index) {
    const size_t luma = size_t(stride()) * size_t(align(height_, 16)), chroma = luma / 4;
    if (picture_.size() != luma + 2 * chroma) picture_.assign(luma + 2 * chroma, 0);
    ihevcd_cxa_video_decode_ip_t in = {};
    ihevcd_cxa_video_decode_op_t out = {};
    ivd_video_decode_ip_t& request = in.s_ivd_video_decode_ip_t;
    request.u4_size = sizeof in;
    request.e_cmd = IVD_CMD_VIDEO_DECODE;
    request.u4_ts = index;
    request.pv_stream_buffer = data.empty() ? nullptr : const_cast<uint8_t*>(data.data());
    request.u4_num_Bytes = UWORD32(data.size());
    request.s_out_buffer.u4_num_bufs = 3;
    const size_t sizes[] = {luma, chroma, chroma}, offsets[] = {0, luma, luma + chroma};
    for (int i = 0; i < 3; ++i) {
      request.s_out_buffer.pu1_bufs[i] = picture_.data() + offsets[i];
      request.s_out_buffer.u4_min_out_buf_size[i] = UWORD32(sizes[i]);
    }
    out.s_ivd_video_decode_op_t.u4_size = sizeof out;
    call(&in, &out);
    return out.s_ivd_video_decode_op_t;
  }

  void take_picture(uint32_t index, std::deque<DecodedBuffer>& out) {
    PictureView picture;
    picture.width = width_;
    picture.height = height_;
    const ptrdiff_t luma = ptrdiff_t(stride()) * align(height_, 16);
    picture.planes[0] = picture_.data();
    picture.planes[1] = picture_.data() + luma;
    picture.planes[2] = picture_.data() + luma + luma / 4;
    picture.strides[0] = stride();
    picture.strides[1] = picture.strides[2] = stride() / 2;
    finish(index, picture, out);
  }

  // The pictures it still holds, in order; dropped without `out`.
  bool drain(std::deque<DecodedBuffer>* out) {
    ivd_ctl_flush_ip_t in = {};
    ivd_ctl_flush_op_t result = {};
    in.u4_size = sizeof in;
    in.e_cmd = IVD_CMD_VIDEO_CTL;
    in.e_sub_cmd = IVD_CMD_CTL_FLUSH;
    result.u4_size = sizeof result;
    if (call(&in, &result) != IV_SUCCESS) return false;
    while (true) {
      const ivd_video_decode_op_t step_out = step({}, 0);
      if (!step_out.u4_output_present) return true;
      if (out) take_picture(step_out.u4_ts, *out);
    }
  }

  void read_colors() {
    ihevcd_cxa_ctl_get_vui_params_ip_t in = {};
    ihevcd_cxa_ctl_get_vui_params_op_t out = {};
    in.u4_size = sizeof in;
    in.e_cmd = IVD_CMD_VIDEO_CTL;
    in.e_sub_cmd = IVD_CONTROL_API_COMMAND_TYPE_T(IHEVCD_CXA_CMD_CTL_GET_VUI_PARAMS);
    out.u4_size = sizeof out;
    if (call(&in, &out) != IV_SUCCESS) return;
    set_colors(out.u1_colour_primaries, out.u1_transfer_characteristics, out.u1_matrix_coefficients, out.u1_video_full_range_flag != 0);
  }

  bool decode(std::span<const uint8_t> data, uint32_t index, bool& has_picture, std::deque<DecodedBuffer>& out, std::string* error) {
    int restarts = 0;
    for (size_t at = 0; at < data.size();) {
      if (!header_seen_) set_mode(IVD_DECODE_HEADER);
      ivd_video_decode_op_t result = step(data.subspan(at), index);
      const uint32_t code = result.u4_error_code & IVD_ERROR_MASK;
      if (code == IVD_MEM_ALLOC_FAILED) return fail("mémoire insuffisante", error);
      if (code == IVD_STREAM_WIDTH_HEIGHT_NOT_SUPPORTED) return fail("taille d'image non prise en charge", error);
      if (code == IVD_RES_CHANGED) {
        if (++restarts > kMostRestarts) return fail("séquences contradictoires", error);
        drain(&out);
        reset();
        set_mode(IVD_DECODE_HEADER);
        result = step(data.subspan(at), index);
      } else if (IS_IVD_FATAL_ERROR(result.u4_error_code)) {
        char text[16];
        std::snprintf(text, sizeof text, "0x%x", unsigned(result.u4_error_code));
        return fail(std::string("décodage impossible (") + text + ")", error);
      }
      if (result.u4_pic_wd > 0 && result.u4_pic_ht > 0) {
        const bool resized = result.u4_pic_wd != UWORD32(width_) || result.u4_pic_ht != UWORD32(height_);
        if (resized && !picture_size_allowed(result.u4_pic_wd, result.u4_pic_ht)) return fail("taille d'image non prise en charge", error);
        if (resized) width_ = int32_t(result.u4_pic_wd), height_ = int32_t(result.u4_pic_ht);
        if (!header_seen_ || resized) {
          header_seen_ = true;
          set_mode(IVD_DECODE_FRAME);
        }
        if (resized) {
          if (++restarts > kMostRestarts) return fail("séquences contradictoires", error);
          continue;  // the same bytes, with room for the picture
        }
      }
      read_colors();
      has_picture = has_picture || result.u4_frame_decoded_flag == 1;
      if (result.u4_output_present) take_picture(result.u4_ts, out);
      if (result.u4_num_bytes_consumed == 0) break;
      at += result.u4_num_bytes_consumed;
      if (has_picture) break;
    }
    return true;
  }

  iv_obj_t* hevc_ = nullptr;
  int32_t width_ = 320, height_ = 240;  // the component's, until the stream tells
  std::vector<uint8_t> picture_;
  bool config_sent_ = false, header_seen_ = false;
  bool failed_ = false, ended_ = false;
};

}  // namespace

std::unique_ptr<Decoder> create_hevc_decoder(const CodecConfig& config) {
  auto decoder = std::make_unique<HevcDecoder>(config);
  if (!decoder->init()) return nullptr;
  return decoder;
}

}  // namespace aa::bridge::media
