// The webcam: see host_camera.h. Media Foundation's source reader, asked for one picture at a time and answering on a
// thread of its own (IMFSourceReaderCallback): a webcam that stops answering cannot keep us waiting.
//
// The mode is the native one nearest to what is asked, given as NV12 by Windows' own converters (among them the decoder
// of MJPEG), or else as one of the formats that to_nv12 reads.
//
// NOT VERIFIED: no automatic test may open the webcam, nor enumerate it (by hand: tools/dev/try-camera.sh).
#ifdef _WIN32
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

#include "common/clock.h"
#include "common/log.h"
#include "framework-bridge/host_camera.h"
#include "framework-bridge/media_foundation.h"
// After windows.h.
#include <mfreadwrite.h>

namespace aa::bridge::camera {

namespace {

using media::Com;

constexpr DWORD kVideo = DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
// A webcam that gives nothing for so long has failed; the first picture may take longer.
constexpr int64_t kFirstMs = 15'000, kSilenceMs = 5'000, kMs = 1'000'000;

struct Api {
  bool ok = false;
  decltype(&::MFCreateAttributes) create_attributes = nullptr;
  decltype(&::MFEnumDeviceSources) enumerate = nullptr;
  decltype(&::MFCreateSourceReaderFromMediaSource) create_reader = nullptr;
};

template <typename F>
F proc(const wchar_t* dll, const char* name) {
  const HMODULE module = LoadLibraryExW(dll, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  return module ? reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(module, name))) : nullptr;
}

const Api& api() {
  static const Api a = [] {
    Api out;
    if (!media::mf().ok) return out;
    out.create_attributes = proc<decltype(&::MFCreateAttributes)>(L"mfplat.dll", "MFCreateAttributes");
    out.enumerate = proc<decltype(&::MFEnumDeviceSources)>(L"mf.dll", "MFEnumDeviceSources");
    out.create_reader =
        proc<decltype(&::MFCreateSourceReaderFromMediaSource)>(L"mfreadwrite.dll", "MFCreateSourceReaderFromMediaSource");
    out.ok = out.create_attributes && out.enumerate && out.create_reader;
    return out;
  }();
  return a;
}

Status status_of(HRESULT hr) {
  if (hr == E_ACCESSDENIED) return Status::kDenied;
  if (hr == MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED || hr == HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED) ||
      hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_GEN_FAILURE)) {
    return Status::kAbsent;
  }
  if (hr == MF_E_VIDEO_RECORDING_DEVICE_PREEMPTED || hr == MF_E_HW_MFT_FAILED_START_STREAMING ||
      hr == HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION) || hr == HRESULT_FROM_WIN32(ERROR_BUSY)) {
    return Status::kBusy;
  }
  return Status::kFailed;
}

Status failure(const char* step, HRESULT hr) {
  log::debug("Camera", std::string("webcam : ") + step + ", HRESULT " + media::hresult(hr));
  return status_of(hr);
}

// The first webcam; S_FALSE when there is none.
HRESULT first_webcam(Com<IMFActivate>& out) {
  Com<IMFAttributes> what;
  HRESULT hr = api().create_attributes(what.out(), 1);
  if (SUCCEEDED(hr)) hr = what->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
  if (FAILED(hr)) return hr;
  IMFActivate** found = nullptr;
  UINT32 count = 0;
  hr = api().enumerate(what.get(), &found, &count);
  if (FAILED(hr)) return hr;
  for (UINT32 i = 0; i < count; ++i) {
    if (i == 0) {
      out.adopt(found[i]);
    } else {
      found[i]->Release();
    }
  }
  CoTaskMemFree(found);
  return count ? S_OK : S_FALSE;
}

class Answers final : public IMFSourceReaderCallback {
 public:
  STDMETHODIMP QueryInterface(REFIID id, void** out) override {
    if (!out) return E_POINTER;
    if (IsEqualGUID(id, IID_IUnknown) || IsEqualGUID(id, IID_IMFSourceReaderCallback)) {
      *out = static_cast<IMFSourceReaderCallback*>(this);
      AddRef();
      return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ULONG(InterlockedIncrement(&references_)); }
  STDMETHODIMP_(ULONG) Release() override {
    const LONG left = InterlockedDecrement(&references_);
    if (left == 0) delete this;
    return ULONG(left);
  }
  STDMETHODIMP OnReadSample(HRESULT hr, DWORD, DWORD flags, LONGLONG, IMFSample* sample) override {
    {
      std::lock_guard<std::mutex> guard(lock_);
      answered_ = true;
      result_ = hr;
      flags_ = flags;
      when_ = clock::monotonic_nanos();
      if (sample) sample->AddRef();
      sample_.adopt(sample);
    }
    changed_.notify_all();
    return S_OK;
  }
  STDMETHODIMP OnFlush(DWORD) override { return S_OK; }
  STDMETHODIMP OnEvent(DWORD, IMFMediaEvent*) override { return S_OK; }

  // The answer to the last ReadSample; false when there is none after `ms`.
  bool take(int ms, HRESULT& hr, DWORD& flags, int64_t& when, Com<IMFSample>& sample) {
    std::unique_lock<std::mutex> guard(lock_);
    if (!changed_.wait_for(guard, std::chrono::milliseconds(ms), [this] { return answered_; })) return false;
    answered_ = false;
    hr = result_, flags = flags_, when = when_;
    if (sample_.get()) sample_->AddRef();
    sample.adopt(sample_.get());
    sample_.reset();
    return true;
  }

 private:
  ~Answers() = default;
  LONG references_ = 1;
  std::mutex lock_;
  std::condition_variable changed_;
  bool answered_ = false;
  HRESULT result_ = S_OK;
  DWORD flags_ = 0;
  int64_t when_ = 0;
  Com<IMFSample> sample_;
};

struct Subtype {
  const GUID* id;
  PixelFormat format;
  int bytes;  // of a row, for two pixels
};
const Subtype kSubtypes[] = {
    {&MFVideoFormat_NV12, PixelFormat::kNv12, 2},   {&MFVideoFormat_YUY2, PixelFormat::kYuy2, 4},
    {&MFVideoFormat_UYVY, PixelFormat::kUyvy, 4},   {&MFVideoFormat_I420, PixelFormat::kI420, 2},
    {&MFVideoFormat_IYUV, PixelFormat::kI420, 2},   {&MFVideoFormat_YV12, PixelFormat::kYv12, 2},
    {&MFVideoFormat_RGB32, PixelFormat::kRgb32, 8}, {&MFVideoFormat_RGB24, PixelFormat::kRgb24, 6},
};

UINT64 pair_of(IMFMediaType* type, const GUID& key) {
  UINT64 v = 0;
  return SUCCEEDED(type->GetUINT64(key, &v)) ? v : 0;
}
UINT32 word_of(IMFMediaType* type, const GUID& key) {
  UINT32 v = 0;
  return SUCCEEDED(type->GetUINT32(key, &v)) ? v : 0;
}

class Webcam final : public Source {
 public:
  ~Webcam() override {
    reader_.reset();
    if (source_) source_->Shutdown();
    source_.reset();
    if (activate_) activate_->ShutdownObject();
    if (answers_) answers_->Release();
  }

  Status open(int32_t width, int32_t height, int32_t fps) {
    HRESULT hr = first_webcam(activate_);
    if (hr == S_FALSE) return Status::kAbsent;
    if (FAILED(hr)) return failure("énumération", hr);
    hr = activate_->ActivateObject(IID_IMFMediaSource, reinterpret_cast<void**>(source_.out()));
    if (FAILED(hr)) return failure("ouverture", hr);
    answers_ = new Answers();
    Com<IMFAttributes> how;
    hr = api().create_attributes(how.out(), 3);
    if (SUCCEEDED(hr)) hr = how->SetUnknown(MF_SOURCE_READER_ASYNC_CALLBACK, answers_);
    if (SUCCEEDED(hr)) hr = how->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
    if (SUCCEEDED(hr)) hr = how->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    if (SUCCEEDED(hr)) hr = api().create_reader(source_.get(), how.get(), reader_.out());
    if (FAILED(hr)) return failure("lecteur", hr);
    hr = choose(width, height, fps);
    if (FAILED(hr)) return failure("format", hr);
    return Status::kOk;
  }

  Status read(Frame& frame, const std::function<bool()>& wanted) override {
    int64_t asked = clock::monotonic_nanos();
    for (;;) {
      if (!pending_) {
        const HRESULT hr = reader_->ReadSample(kVideo, 0, nullptr, nullptr, nullptr, nullptr);
        if (FAILED(hr)) return failure("lecture", hr);
        pending_ = true;
      }
      HRESULT hr = S_OK;
      DWORD flags = 0;
      int64_t when = 0;
      Com<IMFSample> sample;
      if (!answers_->take(50, hr, flags, when, sample)) {
        if (!wanted()) return Status::kWaiting;
        if (clock::monotonic_nanos() - asked > (any_ ? kSilenceMs : kFirstMs) * kMs) return failure("silence", E_FAIL);
        continue;
      }
      pending_ = false;
      if (FAILED(hr)) return failure("image", hr);
      if (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM)) return Status::kAbsent;
      if (flags & (MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED | MF_SOURCE_READERF_NATIVEMEDIATYPECHANGED)) {
        if (FAILED(hr = describe())) return failure("nouveau format", hr);
      }
      if (sample && convert(*sample.get(), frame)) {
        frame.when = when;
        any_ = true;
        return Status::kOk;
      }
      if (!wanted()) return Status::kWaiting;
      if (clock::monotonic_nanos() - asked > (any_ ? kSilenceMs : kFirstMs) * kMs) return failure("images illisibles", E_FAIL);
    }
  }

 private:
  HRESULT choose(int32_t width, int32_t height, int32_t fps) {
    Com<IMFMediaType> best;
    double best_cost = 0;
    for (DWORD i = 0; i < 1000; ++i) {
      Com<IMFMediaType> type;
      if (FAILED(reader_->GetNativeMediaType(kVideo, i, type.out()))) break;
      const UINT64 size = pair_of(type.get(), MF_MT_FRAME_SIZE), rate = pair_of(type.get(), MF_MT_FRAME_RATE);
      const double w = double(size >> 32), h = double(size & 0xFFFFFFFF);
      if (w < 2 || h < 2 || w > 16384 || h > 16384) continue;
      const double hertz = (rate & 0xFFFFFFFF) ? double(rate >> 32) / double(rate & 0xFFFFFFFF) : 0;
      // Too small is worse than too big, and slow worse than either.
      const double scale = std::min(w / width, h / height);
      double cost = scale < 1 ? 4 * (1 / scale - 1) : scale - 1;
      if (hertz < fps * 0.9) cost += 8 * (1 - hertz / fps);
      if (hertz > fps * 1.1) cost += 0.1;
      if (!best || cost < best_cost) {
        type->AddRef();
        best.adopt(type.get());
        best_cost = cost;
      }
    }
    if (!best) return MF_E_INVALIDMEDIATYPE;
    HRESULT hr = reader_->SetCurrentMediaType(kVideo, nullptr, best.get());
    if (FAILED(hr)) return hr;
    for (const Subtype& s : kSubtypes) {
      Com<IMFMediaType> wanted;
      hr = media::mf().create_media_type(wanted.out());
      if (SUCCEEDED(hr)) hr = wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
      if (SUCCEEDED(hr)) hr = wanted->SetGUID(MF_MT_SUBTYPE, *s.id);
      if (SUCCEEDED(hr)) hr = wanted->SetUINT64(MF_MT_FRAME_SIZE, pair_of(best.get(), MF_MT_FRAME_SIZE));
      if (SUCCEEDED(hr)) hr = reader_->SetCurrentMediaType(kVideo, nullptr, wanted.get());
      if (SUCCEEDED(hr)) hr = describe();
      if (SUCCEEDED(hr)) break;
    }
    return hr;
  }

  // What the pictures are from now on.
  HRESULT describe() {
    Com<IMFMediaType> type;
    HRESULT hr = reader_->GetCurrentMediaType(kVideo, type.out());
    GUID subtype{};
    if (SUCCEEDED(hr)) hr = type->GetGUID(MF_MT_SUBTYPE, &subtype);
    if (FAILED(hr)) return hr;
    const Subtype* found = nullptr;
    for (const Subtype& s : kSubtypes) {
      if (IsEqualGUID(*s.id, subtype)) found = &s;
    }
    const UINT64 size = pair_of(type.get(), MF_MT_FRAME_SIZE);
    if (!found || (size >> 32) > 16384 || (size & 0xFFFFFFFF) > 16384) return MF_E_INVALIDMEDIATYPE;
    format_ = found->format;
    width_ = int32_t(size >> 32) & ~1, height_ = int32_t(size & 0xFFFFFFFF) & ~1;
    if (width_ < 2 || height_ < 2) return MF_E_INVALIDMEDIATYPE;
    stride_ = int32_t(word_of(type.get(), MF_MT_DEFAULT_STRIDE));
    if (stride_ == 0) {
      const int64_t row = (int64_t(size >> 32) * found->bytes + 1) / 2;
      const bool rgb = format_ == PixelFormat::kRgb24 || format_ == PixelFormat::kRgb32;
      stride_ = rgb ? -((row + 3) & ~int64_t(3)) : row;  // as a BITMAPINFOHEADER of a positive height
    }
    const UINT32 matrix = word_of(type.get(), MF_MT_YUV_MATRIX), range = word_of(type.get(), MF_MT_VIDEO_NOMINAL_RANGE);
    colors_.standard = matrix == MFVideoTransferMatrix_BT709 ? 1 : 4;
    colors_.range = range == MFNominalRange_0_255 ? 1 : 2;
    colors_.transfer = 3;
    return S_OK;
  }

  bool convert(IMFSample& sample, Frame& frame) {
    Com<IMFMediaBuffer> buffer;
    if (FAILED(sample.ConvertToContiguousBuffer(buffer.out()))) return false;
    BYTE* data = nullptr;
    DWORD length = 0;
    if (FAILED(buffer->Lock(&data, nullptr, &length))) return false;
    bool done = false;
    try {
      done = to_nv12(format_, data, length, stride_, width_, height_, colors_, frame.nv12);
    } catch (...) {
      buffer->Unlock();
      throw;
    }
    buffer->Unlock();
    frame.width = width_, frame.height = height_;
    frame.colors = colors_;
    return done;
  }

  Com<IMFActivate> activate_;
  Com<IMFMediaSource> source_;
  Com<IMFSourceReader> reader_;
  Answers* answers_ = nullptr;
  bool pending_ = false, any_ = false;
  PixelFormat format_ = PixelFormat::kNv12;
  int32_t width_ = 0, height_ = 0;
  int64_t stride_ = 0;
  VideoColors colors_;
};

}  // namespace

std::unique_ptr<Source> open_webcam(int32_t width, int32_t height, int32_t fps, const std::function<bool()>& wanted,
                                    Status& status) {
  status = Status::kAbsent;
  if (!api().ok) return nullptr;
  if (!wanted()) return status = Status::kWaiting, nullptr;
  auto webcam = std::make_unique<Webcam>();
  status = webcam->open(width, height, fps);
  if (status != Status::kOk) return nullptr;
  return webcam;
}

namespace {

std::mutex g_present_lock;
int64_t g_present_asked = 0;  // 0: never
bool g_present = false;

}  // namespace

bool webcam_present() {
  std::lock_guard<std::mutex> guard(g_present_lock);
  if (g_present_asked && clock::monotonic_nanos() - g_present_asked < 2'000 * kMs) return g_present;
  Com<IMFActivate> any;
  g_present = api().ok && first_webcam(any) == S_OK;
  g_present_asked = clock::monotonic_nanos();
  return g_present;
}

void forget_webcam_present() {
  std::lock_guard<std::mutex> guard(g_present_lock);
  g_present_asked = 0;
}

}  // namespace aa::bridge::camera
#endif
