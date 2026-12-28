// The host's default recording device, in WASAPI's shared mode: see audio_capture.h.
//
// The device keeps its own rate and channels (GetMixFormat). It tells of its packets by an event; one that
// refuses this mode is asked every period instead.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <windows.h>
// After windows.h.
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <mmreg.h>

#include "common/clock.h"
#include "framework-bridge/audio_capture.h"

namespace aa::bridge::audio {

namespace {

// KSDATAFORMAT_SUBTYPE_PCM and _IEEE_FLOAT: the tag of the format, then the same end.
constexpr GUID kSubtypePcm = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
constexpr GUID kSubtypeFloat = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};

constexpr REFERENCE_TIME kPolledBuffer = 2'000'000;  // 200 ms, in units of 100 ns

struct Releaser {
  void operator()(IUnknown* p) const { p->Release(); }
};
template <typename T>
using Com = std::unique_ptr<T, Releaser>;

struct HandleCloser {
  void operator()(void* h) const { CloseHandle(h); }
};
using Event = std::unique_ptr<void, HandleCloser>;

struct TaskMemory {
  void operator()(void* p) const { CoTaskMemFree(p); }
};

// COM for the calling thread, as long as this lives.
struct Apartment {
  bool entered = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
  ~Apartment() {
    if (entered) CoUninitialize();
  }
};

HRESULT default_endpoint(Com<IMMDevice>& device) {
  IMMDeviceEnumerator* raw = nullptr;
  HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                reinterpret_cast<void**>(&raw));
  if (FAILED(hr)) return hr;
  const Com<IMMDeviceEnumerator> enumerator(raw);
  IMMDevice* found = nullptr;
  hr = enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &found);
  if (SUCCEEDED(hr)) device.reset(found);
  return hr;
}

class HostMicrophone final : public CaptureSource {
 public:
  ~HostMicrophone() override { stop(); }

  HRESULT open() {
    HRESULT hr = default_endpoint(device_);
    if (FAILED(hr)) return hr;
    if (hr = activate(); FAILED(hr)) return hr;
    WAVEFORMATEX* format = nullptr;
    if (hr = client_->GetMixFormat(&format); FAILED(hr)) return hr;
    format_.reset(format);
    rate_ = format->nSamplesPerSec;
    channels_ = format->nChannels;
    bits_ = format->wBitsPerSample;
    bool pcm = format->wFormatTag == WAVE_FORMAT_PCM;
    float_ = format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
    if (format->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
      const auto& sub = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(format)->SubFormat;
      pcm = IsEqualGUID(sub, kSubtypePcm);
      float_ = IsEqualGUID(sub, kSubtypeFloat);
    }
    const bool known = float_ ? bits_ == 32 : pcm && (bits_ == 16 || bits_ == 32);
    if (!known || rate_ == 0 || channels_ == 0) return AUDCLNT_E_UNSUPPORTED_FORMAT;

    ready_.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!ready_) return HRESULT_FROM_WIN32(GetLastError());
    hr = client_->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 0, 0, format, nullptr);
    if (SUCCEEDED(hr)) hr = client_->SetEventHandle(ready_.get());
    if (FAILED(hr)) {
      // A client whose Initialize failed cannot be initialized again.
      ready_.reset();
      if (hr = activate(); FAILED(hr)) return hr;
      hr = client_->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, kPolledBuffer, 0, format, nullptr);
      if (FAILED(hr)) return hr;
    }
    IAudioCaptureClient* capture = nullptr;
    hr = client_->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&capture));
    if (SUCCEEDED(hr)) capture_.reset(capture);
    return hr;
  }

  uint32_t sample_rate() const override { return rate_; }
  uint32_t channels() const override { return channels_; }

  bool start() override {
    // The packets of before are not for this recording.
    if (!started_) started_ = SUCCEEDED(client_->Reset()) && SUCCEEDED(client_->Start());
    return started_;
  }

  void stop() override {
    if (started_) client_->Stop();
    started_ = false;
  }

  void wait(int ms) override {
    if (!ready_ || WaitForSingleObject(ready_.get(), DWORD(ms)) == WAIT_FAILED) Sleep(DWORD(std::min(ms, 10)));
  }

  bool pull(std::vector<float>& out, int64_t& when) override {
    for (;;) {
      UINT32 waiting = 0;
      if (FAILED(capture_->GetNextPacketSize(&waiting))) return false;
      if (waiting == 0) return true;
      BYTE* data = nullptr;
      UINT32 frames = 0;
      DWORD flags = 0;
      UINT64 at = 0;  // when the first frame was captured, in units of 100 ns of the performance counter
      const HRESULT hr = capture_->GetBuffer(&data, &frames, &flags, nullptr, &at);
      if (hr == AUDCLNT_E_BUFFER_ERROR || hr == AUDCLNT_S_BUFFER_EMPTY) return true;  // at the next pass
      if (FAILED(hr)) return false;
      append(out, data, size_t(frames) * channels_, (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0);
      const bool timed = (flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) == 0 && at != 0;
      when = timed ? monotonic_of(at) + int64_t(frames) * 1'000'000'000 / rate_ : clock::monotonic_nanos();
      if (FAILED(capture_->ReleaseBuffer(frames))) return false;
    }
  }

 private:
  HRESULT activate() {
    client_.reset();
    IAudioClient* client = nullptr;
    const HRESULT hr = device_->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client));
    if (SUCCEEDED(hr)) client_.reset(client);
    return hr;
  }

  static int64_t monotonic_of(UINT64 hundreds) {
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    const int64_t now_hundreds = int64_t(double(now.QuadPart) * 1e7 / double(frequency.QuadPart));
    return clock::monotonic_nanos() - (now_hundreds - int64_t(hundreds)) * 100;
  }

  void append(std::vector<float>& out, const BYTE* data, size_t samples, bool silent) const {
    const size_t from = out.size();
    out.resize(from + samples);  // zeros
    if (silent || !data) return;
    float* to = out.data() + from;
    if (float_) {
      std::memcpy(to, data, samples * sizeof(float));
    } else if (bits_ == 16) {
      const auto* s = reinterpret_cast<const int16_t*>(data);
      std::transform(s, s + samples, to, [](int16_t v) { return float(v) / 32768.0f; });
    } else {
      const auto* s = reinterpret_cast<const int32_t*>(data);
      std::transform(s, s + samples, to, [](int32_t v) { return float(double(v) / 2147483648.0); });
    }
  }

  // The interfaces go before the apartment.
  Apartment apartment_;
  Com<IMMDevice> device_;
  Com<IAudioClient> client_;
  Com<IAudioCaptureClient> capture_;
  std::unique_ptr<WAVEFORMATEX, TaskMemory> format_;
  Event ready_;
  uint32_t rate_ = 0, channels_ = 0, bits_ = 0;
  bool float_ = false, started_ = false;
};

}  // namespace

std::unique_ptr<CaptureSource> open_host_microphone(std::string& error) {
  auto microphone = std::make_unique<HostMicrophone>();
  const HRESULT hr = microphone->open();
  if (SUCCEEDED(hr)) return microphone;
  char text[64];
  std::snprintf(text, sizeof text, "WASAPI 0x%08lx", static_cast<unsigned long>(hr));
  error = hr == E_ACCESSDENIED ? "Windows refuse le micro aux applications de bureau (Paramètres, Confidentialité)"
          : hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND) ? "aucun appareil d'enregistrement"
                                                      : text;
  return nullptr;
}

bool host_microphone_present() {
  // On a thread of its own: the apartment of the caller is not known.
  bool found = false;
  std::thread([&found] {
    const Apartment apartment;
    Com<IMMDevice> device;
    found = SUCCEEDED(default_endpoint(device));
  }).join();
  return found;
}

}  // namespace aa::bridge::audio
