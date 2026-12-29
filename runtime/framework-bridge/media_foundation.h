#pragma once
// Media Foundation, as the decoders (media_codec_mf.cpp) and the encoders (media_encoder.cpp) of
// MediaCodec use it: its entry points loaded at run time, and the COM references they give.
// Windows only.
#include <string>

#include <windows.h>
#include <objbase.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mftransform.h>

namespace aa::bridge::media {

template <typename T>
class Com {
 public:
  Com() = default;
  Com(const Com&) = delete;
  Com& operator=(const Com&) = delete;
  ~Com() { reset(); }
  void reset() {
    if (p_) p_->Release();
    p_ = nullptr;
  }
  T** out() {
    reset();
    return &p_;
  }
  T* get() const { return p_; }
  T* operator->() const { return p_; }
  explicit operator bool() const { return p_ != nullptr; }
  // Takes over a reference the caller owns.
  void adopt(T* p) {
    reset();
    p_ = p;
  }

 private:
  T* p_ = nullptr;
};

std::string hresult(HRESULT hr);

// mfplat.dll's entry points, loaded once: linking against it would keep the program from
// starting where Media Foundation is absent.
struct MfApi {
  bool ok = false;
  std::string error;
  decltype(&::MFTEnumEx) enum_ex = nullptr;
  decltype(&::MFCreateMediaType) create_media_type = nullptr;
  decltype(&::MFCreateSample) create_sample = nullptr;
  decltype(&::MFCreateMemoryBuffer) create_memory_buffer = nullptr;
};
const MfApi& mf();

}  // namespace aa::bridge::media
