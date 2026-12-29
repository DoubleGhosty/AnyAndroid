// Windows' own source of positions: see host_location.h.
//
// Windows.Devices.Geolocation, and not the older ILocation of locationapi.h: Microsoft has deprecated the latter,
// and only the former asks the user (Geolocator.RequestAccessAsync) and says what they answered. Positions are asked
// one by one (GetGeopositionAsync with an age and a time-out) and not awaited as events (PositionChanged): a PC that
// does not move gives no event, and the pace is that of the applications' requests.
//
// AppCapability (Windows 10 1903) tells the user's answer without a question; without it, the state of a Geolocator.
// Neither gives a position.
//
// NOT VERIFIED: no automatic test may read the PC's position (by hand: tools/dev/try-location.sh).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <functional>
#include <limits>
#include <memory>
#include <thread>

#include <windows.h>
// After windows.h.
#include <asyncinfo.h>
#include <roapi.h>
#include <windows.devices.geolocation.h>
#include <windows.security.authorization.appcapabilityaccess.h>
#include <winstring.h>

#include "common/clock.h"
#include "common/log.h"
#include "framework-bridge/host_location.h"

namespace aa::bridge::location {

// What the header of MinGW does not have. Not in an unnamed namespace: GCC would see that no class of this file implements
// them, and drop the calls. IAsyncOperation<GeolocationAccessStatus>:
namespace abi {

struct AccessOperation : public IInspectable {
  virtual HRESULT STDMETHODCALLTYPE put_Completed(IUnknown* handler) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_Completed(IUnknown** handler) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetResults(INT32* status) = 0;
};
struct GeolocatorStatics : public IInspectable {
  virtual HRESULT STDMETHODCALLTYPE RequestAccessAsync(AccessOperation** operation) = 0;
};

}  // namespace abi

namespace {

using namespace abi;
namespace geo = ABI::Windows::Devices::Geolocation;
namespace consent = ABI::Windows::Security::Authorization::AppCapabilityAccess;
namespace foundation = ABI::Windows::Foundation;

constexpr IID kGeolocatorStatics = {0x9A8E7571, 0x2DF5, 0x4591, {0x9F, 0x87, 0xEB, 0x5F, 0xD8, 0x94, 0xE9, 0xB7}};
// GeolocationAccessStatus.
constexpr INT32 kAccessAllowed = 1, kAccessDenied = 2;

constexpr wchar_t kGeolocator[] = L"Windows.Devices.Geolocation.Geolocator";
constexpr wchar_t kAppCapability[] = L"Windows.Security.Authorization.AppCapabilityAccess.AppCapability";

// A cold GNSS receiver may need this long.
constexpr int64_t kReadMs = 30'000;
constexpr DWORD kPollMs = 50;
// Between the 1st of January 1601 and 1970, in units of 100 ns.
constexpr int64_t kEpoch = 116'444'736'000'000'000;

struct Releaser {
  void operator()(IUnknown* p) const { p->Release(); }
};
template <typename T>
using Com = std::unique_ptr<T, Releaser>;

// The Windows Runtime for the calling thread, as long as this lives.
struct Apartment {
  bool entered = SUCCEEDED(RoInitialize(RO_INIT_MULTITHREADED));
  ~Apartment() {
    if (entered) RoUninitialize();
  }
};

struct Name {
  explicit Name(const wchar_t* text) { WindowsCreateString(text, UINT32(std::wcslen(text)), &value); }
  ~Name() { WindowsDeleteString(value); }
  Name(const Name&) = delete;
  Name& operator=(const Name&) = delete;
  HSTRING value = nullptr;
};

template <typename T>
HRESULT factory(const wchar_t* type, const IID& id, Com<T>& out) {
  const Name name(type);
  void* found = nullptr;
  const HRESULT hr = RoGetActivationFactory(name.value, id, &found);
  if (SUCCEEDED(hr)) out.reset(static_cast<T*>(found));
  return SUCCEEDED(hr) && !found ? E_POINTER : hr;
}

HRESULT new_geolocator(Com<geo::IGeolocator>& out) {
  const Name name(kGeolocator);
  IInspectable* raw = nullptr;
  HRESULT hr = RoActivateInstance(name.value, &raw);
  if (FAILED(hr)) return hr;
  const Com<IInspectable> instance(raw);
  geo::IGeolocator* found = nullptr;
  hr = instance->QueryInterface(__uuidof(geo::IGeolocator), reinterpret_cast<void**>(&found));
  if (SUCCEEDED(hr)) out.reset(found);
  return hr;
}

// An HRESULT, never a position.
void say(const char* step, HRESULT hr) {
  aa::log::print_error("[AnyAndroid] position : Windows, %s : 0x%08lx\n", step, static_cast<unsigned long>(hr));
}

Access current_access() {
  Com<consent::IAppCapabilityStatics> statics;
  auto answer = consent::AppCapabilityAccessStatus_NotDeclaredByApp;
  if (SUCCEEDED(factory(kAppCapability, __uuidof(consent::IAppCapabilityStatics), statics))) {
    const Name location(L"location");
    consent::IAppCapability* raw = nullptr;
    if (SUCCEEDED(statics->Create(location.value, &raw)) && raw) {
      const Com<consent::IAppCapability> capability(raw);
      if (FAILED(capability->CheckAccess(&answer))) answer = consent::AppCapabilityAccessStatus_NotDeclaredByApp;
    }
  }
  if (answer == consent::AppCapabilityAccessStatus_DeniedByUser || answer == consent::AppCapabilityAccessStatus_DeniedBySystem) {
    return Access::kDenied;
  }
  Com<geo::IGeolocator> locator;
  auto status = geo::PositionStatus_NotAvailable;
  if (FAILED(new_geolocator(locator)) || FAILED(locator->get_LocationStatus(&status)) || status == geo::PositionStatus_NotAvailable) {
    return Access::kUnavailable;
  }
  // Not asked yet: the first application that wants a position has Windows ask, and until then this may say "disabled".
  if (answer == consent::AppCapabilityAccessStatus_UserPromptRequired) return Access::kAllowed;
  return status == geo::PositionStatus_Disabled ? Access::kDenied : Access::kAllowed;
}

// Until the operation has ended (its own result), nobody wants it any more (E_ABORT) or `ms` have passed (0: never).
HRESULT finish(IUnknown* operation, int64_t ms, const std::function<bool()>& wanted) {
  IAsyncInfo* raw = nullptr;
  HRESULT hr = operation->QueryInterface(__uuidof(IAsyncInfo), reinterpret_cast<void**>(&raw));
  if (FAILED(hr)) return hr;
  const Com<IAsyncInfo> info(raw);
  const int64_t start = clock::monotonic_nanos();
  for (;;) {
    AsyncStatus status = AsyncStatus::Started;
    if (hr = info->get_Status(&status); FAILED(hr)) return hr;
    if (status == AsyncStatus::Completed) return S_OK;
    if (status == AsyncStatus::Canceled) return E_ABORT;
    if (status == AsyncStatus::Error) {
      HRESULT code = E_FAIL;
      return SUCCEEDED(info->get_ErrorCode(&code)) && FAILED(code) ? code : E_FAIL;
    }
    if (!wanted()) return E_ABORT;
    if (ms > 0 && (clock::monotonic_nanos() - start) / 1'000'000 >= ms) return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    Sleep(kPollMs);
  }
}

void cancel(IUnknown* operation) {
  IAsyncInfo* info = nullptr;
  if (FAILED(operation->QueryInterface(__uuidof(IAsyncInfo), reinterpret_cast<void**>(&info)))) return;
  info->Cancel();
  info->Release();
}

double optional_value(HRESULT hr, foundation::IReference<DOUBLE>* reference, double least, double most) {
  if (FAILED(hr) || !reference) return kUnknown;
  double value = kUnknown;
  if (FAILED(reference->get_Value(&value)) || !(value >= least && value <= most)) value = kUnknown;
  reference->Release();
  return value;
}

class WindowsLocation final : public Source {
 public:
  Access open(bool accurate, const std::function<bool()>& wanted, bool& opened) {
    opened = false;
    if (const Access known = current_access(); known != Access::kAllowed) return known;
    Com<GeolocatorStatics> statics;
    HRESULT hr = factory(kGeolocator, kGeolocatorStatics, statics);
    if (FAILED(hr)) {
      say("service", hr);
      return Access::kUnavailable;
    }
    AccessOperation* raw = nullptr;
    if (hr = statics->RequestAccessAsync(&raw); FAILED(hr) || !raw) {
      say("autorisation", hr);
      return Access::kAllowed;
    }
    const Com<AccessOperation> question(raw);
    // Windows' question stays on the screen when the application gives up: not cancelled, its answer is kept by Windows.
    if (hr = finish(question.get(), 0, wanted); FAILED(hr)) {
      if (hr != E_ABORT) say("autorisation", hr);
      return Access::kAllowed;
    }
    INT32 answer = 0;
    if (hr = question->GetResults(&answer); FAILED(hr)) {
      say("autorisation", hr);
      return Access::kAllowed;
    }
    if (answer == kAccessDenied) return Access::kDenied;
    if (answer != kAccessAllowed) return Access::kAllowed;  // no answer: asked again later
    // Made after the answer: an older one could keep its former state.
    if (hr = new_geolocator(locator_); FAILED(hr)) {
      say("service", hr);
      return Access::kUnavailable;
    }
    hr = locator_->put_DesiredAccuracy(accurate ? geo::PositionAccuracy_High : geo::PositionAccuracy_Default);
    if (FAILED(hr)) say("précision", hr);
    opened = true;
    return Access::kAllowed;
  }

  Outcome read(int64_t max_age_ms, const std::function<bool()>& wanted, Fix& fix) override {
    foundation::IAsyncOperation<geo::Geoposition*>* raw = nullptr;
    foundation::TimeSpan age = {}, timeout = {};
    age.Duration = max_age_ms * 10'000;
    timeout.Duration = kReadMs * 10'000;
    HRESULT hr = locator_->GetGeopositionAsyncWithAgeAndTimeout(age, timeout, &raw);
    if (FAILED(hr) || !raw) return failure(FAILED(hr) ? hr : E_POINTER);
    const Com<foundation::IAsyncOperation<geo::Geoposition*>> operation(raw);
    if (hr = finish(operation.get(), kReadMs + 1'000, wanted); FAILED(hr)) {
      if (hr == E_ABORT || hr == HRESULT_FROM_WIN32(ERROR_TIMEOUT)) cancel(operation.get());
      return hr == E_ABORT ? Outcome::kNothing : failure(hr);
    }
    geo::IGeoposition* position = nullptr;
    if (hr = operation->GetResults(&position); FAILED(hr) || !position) return failure(FAILED(hr) ? hr : E_POINTER);
    const Com<geo::IGeoposition> found(position);
    geo::IGeocoordinate* coordinate = nullptr;
    if (hr = found->get_Coordinate(&coordinate); FAILED(hr) || !coordinate) return failure(FAILED(hr) ? hr : E_POINTER);
    const Com<geo::IGeocoordinate> point(coordinate);
    foundation::DateTime time = {};
    if (FAILED(hr = point->get_Latitude(&fix.latitude)) || FAILED(hr = point->get_Longitude(&fix.longitude)) ||
        FAILED(hr = point->get_Accuracy(&fix.accuracy)) || FAILED(hr = point->get_Timestamp(&time))) {
      return failure(hr);
    }
    if (!(std::abs(fix.latitude) <= 90 && std::abs(fix.longitude) <= 180 && fix.accuracy >= 0 && std::isfinite(fix.accuracy))) {
      return failure(E_INVALIDARG);
    }
    constexpr double kMost = std::numeric_limits<float>::max();
    foundation::IReference<DOUBLE>* value = nullptr;
    hr = point->get_Altitude(&value);
    fix.altitude = optional_value(hr, value, -kMost, kMost);
    value = nullptr;
    hr = point->get_AltitudeAccuracy(&value);
    fix.vertical_accuracy = optional_value(hr, value, 0, kMost);
    value = nullptr;
    hr = point->get_Heading(&value);
    fix.bearing = optional_value(hr, value, 0, 360);
    value = nullptr;
    hr = point->get_Speed(&value);
    fix.speed = optional_value(hr, value, 0, kMost);
    FILETIME file = {};
    GetSystemTimePreciseAsFileTime(&file);
    const int64_t utc = (int64_t(file.dwHighDateTime) << 32) | int64_t(file.dwLowDateTime);
    // Its age by the PC's clock; one from the future is of now.
    const int64_t old = time.UniversalTime > kEpoch ? std::max<int64_t>(0, utc - time.UniversalTime) : 0;
    fix.when = clock::monotonic_nanos() - old * 100;
    return Outcome::kFix;
  }

  int64_t least_interval_ms() const override { return 1'000; }

 private:
  Outcome failure(HRESULT hr) {
    if (hr == E_ACCESSDENIED) return Outcome::kDenied;
    if (hr != told_) say("lecture", hr);
    told_ = hr;
    const Access now = current_access();
    return now == Access::kDenied ? Outcome::kDenied : now == Access::kUnavailable ? Outcome::kGone : Outcome::kNothing;
  }

  // The interfaces go before the apartment.
  Apartment apartment_;
  Com<geo::IGeolocator> locator_;
  HRESULT told_ = S_OK;  // a failure that lasts is written once
};

}  // namespace

std::unique_ptr<Source> open_windows_location(bool accurate, const std::function<bool()>& wanted, Access& access) {
  auto source = std::make_unique<WindowsLocation>();
  bool opened = false;
  access = source->open(accurate, wanted, opened);
  if (!opened) return nullptr;
  return source;
}

Access windows_location_access() {
  // On a thread of its own: the apartment of the caller is not known.
  Access access = Access::kUnavailable;
  std::thread([&access] {
    const Apartment apartment;
    access = current_access();
  }).join();
  return access;
}

}  // namespace aa::bridge::location
