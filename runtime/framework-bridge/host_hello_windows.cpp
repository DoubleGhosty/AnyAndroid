// Windows Hello's own question: see host_hello.h.
//
// Windows.Security.Credentials.UI.UserConsentVerifier, by its ABI. A desktop program has to say which window asks
// (IUserConsentVerifierInterop, Windows 11), else the prompt may open behind it. Operations are polled, not awaited with a
// handler: there is one at a time, for seconds or minutes.
//
// NOT VERIFIED: no test may open this prompt on the owner's desktop (by hand: tools/dev/try-hello.sh).
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cwchar>
#include <memory>
#include <mutex>
#include <string>

#include <windows.h>
// After windows.h.
#include <asyncinfo.h>
#include <inspectable.h>
#include <roapi.h>
#include <winstring.h>

#include "common/log.h"
#include "common/text.h"
#include "framework-bridge/host_hello.h"

namespace aa::bridge::hello {

// What the headers of MinGW do not have. Not in an unnamed namespace: GCC would see that no class of this file implements
// them, and drop the calls.
namespace abi {

// IAsyncOperation<UserConsentVerificationResult> and IAsyncOperation<UserConsentVerifierAvailability>.
struct ConsentOperation : public IInspectable {
  virtual HRESULT STDMETHODCALLTYPE put_Completed(IUnknown* handler) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_Completed(IUnknown** handler) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetResults(INT32* result) = 0;
};
struct UserConsentVerifierStatics : public IInspectable {
  virtual HRESULT STDMETHODCALLTYPE CheckAvailabilityAsync(ConsentOperation** operation) = 0;
  virtual HRESULT STDMETHODCALLTYPE RequestVerificationAsync(HSTRING message, ConsentOperation** operation) = 0;
};
struct UserConsentVerifierInterop : public IInspectable {
  virtual HRESULT STDMETHODCALLTYPE RequestVerificationForWindowAsync(HWND window, HSTRING message, REFIID operation_id,
                                                                      void** operation) = 0;
};

}  // namespace abi

namespace {

using namespace abi;

constexpr wchar_t kVerifier[] = L"Windows.Security.Credentials.UI.UserConsentVerifier";
constexpr IID kStatics = {0xAF4F3F91, 0x564C, 0x4DDC, {0xB8, 0xB5, 0x97, 0x34, 0x47, 0x62, 0x7C, 0x65}};
constexpr IID kInterop = {0x39E050C3, 0x4E74, 0x441A, {0x8D, 0xC0, 0xB8, 0x11, 0x04, 0xDF, 0x94, 0x9C}};
constexpr IID kResultOperation = {0xFD596FFD, 0x2318, 0x558F, {0x9D, 0xBE, 0xD2, 0x1D, 0xF4, 0x37, 0x64, 0xA5}};
constexpr IID kAsyncInfo = {0x00000036, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

constexpr ULONGLONG kAvailabilityMs = 2'000;
// What Windows has to close its prompt after a cancellation.
constexpr ULONGLONG kCancelMs = 5'000;
constexpr size_t kMaxMessage = 1024;

struct Releaser {
  void operator()(IUnknown* p) const { p->Release(); }
};
template <typename T>
using Com = std::unique_ptr<T, Releaser>;

// An HRESULT, never what was asked.
void say(const char* step, HRESULT hr) {
  aa::log::print_error("[AnyAndroid] Windows Hello, %s : 0x%08lx\n", step, static_cast<unsigned long>(hr));
}

// The threads that ask have no apartment of their own: that of the process, kept to its end.
HRESULT enter() {
  static const HRESULT entered = [] {
    CO_MTA_USAGE_COOKIE cookie;
    return CoIncrementMTAUsage(&cookie);
  }();
  return entered;
}

template <typename T>
HRESULT factory(const IID& id, Com<T>& out) {
  HRESULT hr = enter();
  if (FAILED(hr)) return hr;
  HSTRING name = nullptr;
  hr = WindowsCreateString(kVerifier, UINT32(std::wcslen(kVerifier)), &name);
  if (FAILED(hr)) return hr;
  void* found = nullptr;
  hr = RoGetActivationFactory(name, id, &found);
  WindowsDeleteString(name);
  if (SUCCEEDED(hr)) out.reset(static_cast<T*>(found));
  return SUCCEEDED(hr) && !found ? E_POINTER : hr;
}

HRESULT info_of(ConsentOperation& operation, Com<IAsyncInfo>& out) {
  void* found = nullptr;
  const HRESULT hr = operation.QueryInterface(kAsyncInfo, &found);
  if (SUCCEEDED(hr)) out.reset(static_cast<IAsyncInfo*>(found));
  return SUCCEEDED(hr) && !found ? E_POINTER : hr;
}

// Until `operation` ends or `give_up` says so: then `status` is still Started.
template <typename F>
HRESULT poll(IAsyncInfo& info, AsyncStatus& status, F give_up) {
  status = Started;
  for (DWORD delay = 1;; delay = std::min<DWORD>(delay * 2, 20)) {
    const HRESULT hr = info.get_Status(&status);
    if (FAILED(hr) || status != Started || give_up()) return hr;
    Sleep(delay);
  }
}

class WindowsVerification final : public Verification {
 public:
  WindowsVerification(Com<ConsentOperation> operation, Com<IAsyncInfo> info)
      : operation_(std::move(operation)), info_(std::move(info)) {}

  ~WindowsVerification() override {
    if (ended_) info_->Close();  // not allowed on one that still runs
  }

  Result wait() override {
    AsyncStatus status = Started;
    HRESULT hr = poll(*info_, status, [this] {
      const ULONGLONG since = canceled_.load();
      return since != 0 && GetTickCount64() - since >= kCancelMs;
    });
    ended_ = SUCCEEDED(hr) && status != Started;
    INT32 result = -1;
    if (SUCCEEDED(hr) && status == Completed) hr = operation_->GetResults(&result);
    // Whoever canceled was told so: what Windows says afterwards is for nobody, above all a success.
    if (canceled_.load() != 0) return Result::kCanceled;
    if (FAILED(hr)) {
      say("résultat", hr);
      return Result::kFailed;
    }
    if (status == Canceled) return Result::kCanceled;
    if (status != Completed) {
      HRESULT code = E_FAIL;
      info_->get_ErrorCode(&code);
      say("demande", code);
      return Result::kFailed;
    }
    switch (result) {  // UserConsentVerificationResult
      case 0: return Result::kVerified;
      case 2: return Result::kNotConfigured;
      case 4: return Result::kBusy;
      case 5: return Result::kRetriesExhausted;
      case 6: return Result::kCanceled;
      default: return Result::kFailed;  // DeviceNotPresent, DisabledByPolicy, and what a later Windows may add
    }
  }

  void cancel() override {
    ULONGLONG none = 0;
    if (!canceled_.compare_exchange_strong(none, std::max<ULONGLONG>(GetTickCount64(), 1))) return;
    const HRESULT hr = info_->Cancel();
    if (FAILED(hr)) say("annulation", hr);
  }

 private:
  const Com<ConsentOperation> operation_;
  const Com<IAsyncInfo> info_;
  std::atomic<ULONGLONG> canceled_{0};  // when, by GetTickCount64
  bool ended_ = false;
};

}  // namespace

Availability windows_availability() {
  Com<UserConsentVerifierStatics> statics;
  HRESULT hr = factory(kStatics, statics);
  if (FAILED(hr)) {
    say("disponibilité", hr);
    return Availability::kUnknown;
  }
  ConsentOperation* raw = nullptr;
  hr = statics->CheckAvailabilityAsync(&raw);
  const Com<ConsentOperation> operation(raw);
  Com<IAsyncInfo> info;
  if (SUCCEEDED(hr)) hr = operation ? info_of(*operation, info) : E_POINTER;
  AsyncStatus status = Started;
  INT32 answer = -1;
  if (SUCCEEDED(hr)) {
    const ULONGLONG since = GetTickCount64();
    hr = poll(*info, status, [since] { return GetTickCount64() - since >= kAvailabilityMs; });
    if (SUCCEEDED(hr)) hr = status == Completed ? operation->GetResults(&answer) : status == Started ? HRESULT(RPC_E_TIMEOUT) : E_FAIL;
  }
  if (FAILED(hr)) {
    say("disponibilité", hr);
    return Availability::kUnknown;
  }
  switch (answer) {  // UserConsentVerifierAvailability
    case 0: return Availability::kConfigured;
    case 4: return Availability::kUnknown;  // DeviceBusy
    default: return Availability::kNotConfigured;
  }
}

std::unique_ptr<Verification> windows_start(void* window, const std::string& message, std::string& why) {
  const HWND owner = static_cast<HWND>(window);
  if (!IsWindow(owner) || !IsWindowVisible(owner)) {
    why = "la fenêtre de l'appareil n'est pas affichée";
    return nullptr;
  }
  const auto failed = [&why](const char* step, HRESULT hr) {
    say(step, hr);
    why = std::string("Windows Hello : ") + step;
    return nullptr;
  };
  Com<UserConsentVerifierInterop> interop;
  HRESULT hr = factory(kInterop, interop);
  if (FAILED(hr)) return failed("service absent", hr);
  std::u16string text = aa::text::utf8_to_utf16(message);
  if (text.size() > kMaxMessage) {
    text.resize(kMaxMessage);
    if ((text.back() & 0xFC00) == 0xD800) text.pop_back();  // half a pair
  }
  HSTRING shown = nullptr;
  hr = WindowsCreateString(reinterpret_cast<const wchar_t*>(text.data()), UINT32(text.size()), &shown);
  if (FAILED(hr)) return failed("texte", hr);
  void* raw = nullptr;
  hr = interop->RequestVerificationForWindowAsync(owner, shown, kResultOperation, &raw);
  WindowsDeleteString(shown);
  Com<ConsentOperation> operation(static_cast<ConsentOperation*>(raw));
  if (FAILED(hr) || !operation) return failed("demande", FAILED(hr) ? hr : E_POINTER);
  Com<IAsyncInfo> info;
  hr = info_of(*operation, info);
  if (FAILED(hr)) return failed("suivi de la demande", hr);
  return std::make_unique<WindowsVerification>(std::move(operation), std::move(info));
}

}  // namespace aa::bridge::hello
