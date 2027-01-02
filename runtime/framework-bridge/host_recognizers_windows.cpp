// Windows' own recognizers: see host_recognizers.h.
//
// SAPI 5's recognizer in this process (CLSID_SpInprocRecognizer) and its dictation, which needs neither the network nor a
// setting. Windows.Media.SpeechRecognition is not for a program without a package identity, and its dictation is a web
// service. The recognizers are the tokens of SPCAT_RECOGNIZERS, each with the languages it knows: many a PC has none.
//
// A session has one thread, which makes, drives and releases all that is SAPI's, and queues its events. It touches neither
// Java nor the files of the device. The sound goes through a stream that the engine reads: a read waits for what it asks,
// and a short one is the end.
//
// No automatic test may depend on the recognizers of the PC (by hand: tools/dev/try-recognition.sh).
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <windows.h>
// After windows.h.
#include <mmreg.h>
#include <objbase.h>
#include <sapi.h>

#include "common/text.h"
#include "framework-bridge/host_recognizers.h"

namespace aa::bridge::recognizers {

namespace {

// Of sapi.h, which only declares them: here, so that no library is needed beside ole32.
constexpr CLSID kInprocRecognizer = {0x41b89b6b, 0x9399, 0x11d2, {0x96, 0x23, 0x00, 0xc0, 0x4f, 0x8e, 0xe6, 0x28}};
constexpr CLSID kStream = {0x715d9c59, 0x4442, 0x11d2, {0x96, 0x05, 0x00, 0xc0, 0x4f, 0x8e, 0xe6, 0x28}};
constexpr CLSID kTokenCategory = {0xa910187f, 0x0c7a, 0x45ac, {0x92, 0xcc, 0x59, 0xed, 0xaf, 0xb7, 0x7b, 0x53}};
constexpr CLSID kToken = {0xef411752, 0x3736, 0x4cb4, {0x9c, 0x8c, 0x8e, 0xf4, 0xcc, 0xb5, 0x8e, 0xfe}};
// SPDFID_WaveFormatEx: the format is the WAVEFORMATEX given with it.
constexpr GUID kWaveFormat = {0xc31adbae, 0x527f, 0x4ff5, {0xa2, 0x30, 0xf6, 0x2b, 0xb6, 0x1f, 0xf7, 0x0c}};
constexpr wchar_t kRecognizers[] = L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech\\Recognizers";

struct Releaser {
  void operator()(IUnknown* p) const { p->Release(); }
};
template <typename T>
using Com = std::unique_ptr<T, Releaser>;

// Takes what a call gives by its last argument.
template <typename T, typename Call>
HRESULT take(Com<T>& out, Call&& call) {
  T* raw = nullptr;
  const HRESULT hr = call(&raw);
  out.reset(raw);
  return SUCCEEDED(hr) && !raw ? E_POINTER : hr;
}

template <typename T>
HRESULT create(const CLSID& type, Com<T>& out) {
  return take(out, [&](T** raw) {
    return CoCreateInstance(type, nullptr, CLSCTX_INPROC_SERVER, __uuidof(T), reinterpret_cast<void**>(raw));
  });
}

struct TaskFree {
  void operator()(void* p) const { CoTaskMemFree(p); }
};
// The text a call gives; empty when it gives none.
template <typename Call>
std::wstring text_of(Call&& call) {
  wchar_t* raw = nullptr;
  const HRESULT hr = call(&raw);
  const std::unique_ptr<wchar_t, TaskFree> owned(raw);
  return SUCCEEDED(hr) && raw ? std::wstring(raw) : std::wstring();
}

struct Apartment {
  HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  ~Apartment() {
    if (SUCCEEDED(hr)) CoUninitialize();
  }
  bool usable() const { return SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE; }
};

std::string failed(const char* step, HRESULT hr) {
  char out[120];
  std::snprintf(out, sizeof out, "%s : 0x%08lx", step, static_cast<unsigned long>(hr));
  return out;
}

// --- Which ones there are -----------------------------------------------------------------------------------

struct Installed {
  std::wstring id;
  std::vector<std::string> languages;
  bool is_default = false;
};

// "40C;C": the identifiers of Windows' languages, in hexadecimal.
std::vector<std::string> tags_of(const std::wstring& identifiers) {
  std::vector<std::string> out;
  for (size_t at = 0; at < identifiers.size();) {
    const size_t end = std::min(identifiers.find(L';', at), identifiers.size());
    const std::wstring one = identifiers.substr(at, end - at);
    at = end + 1;
    wchar_t* stop = nullptr;
    const unsigned long id = std::wcstoul(one.c_str(), &stop, 16);
    wchar_t name[LOCALE_NAME_MAX_LENGTH];
    if (one.empty() || *stop || id == 0 || LCIDToLocaleName(LCID(id), name, LOCALE_NAME_MAX_LENGTH, 0) <= 1) continue;
    out.push_back(text::from_wide(name));
  }
  return out;
}

// The default one first.
std::vector<Installed> installed() {
  std::vector<Installed> out;
  Com<ISpObjectTokenCategory> category;
  Com<IEnumSpObjectTokens> tokens;
  // A PC without recognizers does not have the category.
  if (FAILED(create(kTokenCategory, category)) || FAILED(category->SetId(kRecognizers, FALSE)) ||
      FAILED(take(tokens, [&](IEnumSpObjectTokens** raw) { return category->EnumTokens(nullptr, nullptr, raw); }))) {
    return out;
  }
  const std::wstring preferred = text_of([&](wchar_t** raw) { return category->GetDefaultTokenId(raw); });
  ULONG count = 0;
  tokens->GetCount(&count);
  for (ULONG i = 0; i < count; i++) {
    Com<ISpObjectToken> token;
    Com<ISpDataKey> attributes;
    if (FAILED(take(token, [&](ISpObjectToken** raw) { return tokens->Item(i, raw); })) ||
        FAILED(take(attributes, [&](ISpDataKey** raw) { return token->OpenKey(L"Attributes", raw); }))) {
      continue;
    }
    Installed one;
    one.id = text_of([&](wchar_t** raw) { return token->GetId(raw); });
    one.languages = tags_of(text_of([&](wchar_t** raw) { return attributes->GetStringValue(L"Language", raw); }));
    one.is_default = !preferred.empty() && _wcsicmp(one.id.c_str(), preferred.c_str()) == 0;
    if (!one.id.empty() && !one.languages.empty()) out.push_back(std::move(one));
  }
  std::stable_partition(out.begin(), out.end(), [](const Installed& r) { return r.is_default; });
  return out;
}

// --- The sound -----------------------------------------------------------------------------------------------

class Pipe final : public IStream {
 public:
  void append(const int16_t* samples, size_t count) {
    std::lock_guard<std::mutex> guard(lock_);
    if (ended_) return;
    const auto* bytes = reinterpret_cast<const uint8_t*>(samples);
    waiting_.insert(waiting_.end(), bytes, bytes + count * sizeof *samples);
    changed_.notify_all();
  }
  void end() {
    std::lock_guard<std::mutex> guard(lock_);
    ended_ = true;
    changed_.notify_all();
  }

  STDMETHODIMP QueryInterface(REFIID id, void** out) override {
    if (!out) return E_POINTER;
    const bool known = id == IID_IUnknown || id == IID_ISequentialStream || id == IID_IStream;
    *out = known ? static_cast<IStream*>(this) : nullptr;
    if (known) AddRef();
    return known ? S_OK : E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ULONG(InterlockedIncrement(&references_)); }
  STDMETHODIMP_(ULONG) Release() override {
    const LONG left = InterlockedDecrement(&references_);
    if (left == 0) delete this;
    return ULONG(left);
  }

  STDMETHODIMP Read(void* out, ULONG size, ULONG* read) override {
    if (!out) return STG_E_INVALIDPOINTER;
    std::unique_lock<std::mutex> guard(lock_);
    changed_.wait(guard, [&] { return ended_ || waiting_.size() >= size; });
    const size_t n = std::min<size_t>(size, waiting_.size());
    std::copy_n(waiting_.begin(), n, static_cast<uint8_t*>(out));
    waiting_.erase(waiting_.begin(), waiting_.begin() + ptrdiff_t(n));
    position_ += n;
    if (read) *read = ULONG(n);
    return S_OK;
  }
  // Forward only: where it is can be asked.
  STDMETHODIMP Seek(LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER* position) override {
    std::lock_guard<std::mutex> guard(lock_);
    const bool stays = (origin == STREAM_SEEK_CUR && move.QuadPart == 0) ||
                       (origin == STREAM_SEEK_SET && move.QuadPart >= 0 && uint64_t(move.QuadPart) == position_);
    if (!stays) return STG_E_INVALIDFUNCTION;
    if (position) position->QuadPart = position_;
    return S_OK;
  }
  STDMETHODIMP Stat(STATSTG* out, DWORD) override {
    if (!out) return STG_E_INVALIDPOINTER;
    std::lock_guard<std::mutex> guard(lock_);
    *out = {};
    out->type = STGTY_STREAM;
    out->cbSize.QuadPart = position_ + waiting_.size();
    out->grfMode = STGM_READ;
    return S_OK;
  }
  STDMETHODIMP Write(const void*, ULONG, ULONG*) override { return STG_E_ACCESSDENIED; }
  STDMETHODIMP SetSize(ULARGE_INTEGER) override { return STG_E_INVALIDFUNCTION; }
  STDMETHODIMP CopyTo(IStream*, ULARGE_INTEGER, ULARGE_INTEGER*, ULARGE_INTEGER*) override { return E_NOTIMPL; }
  STDMETHODIMP Commit(DWORD) override { return S_OK; }
  STDMETHODIMP Revert() override { return STG_E_REVERTED; }
  STDMETHODIMP LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return STG_E_INVALIDFUNCTION; }
  STDMETHODIMP UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return STG_E_INVALIDFUNCTION; }
  STDMETHODIMP Clone(IStream**) override { return E_NOTIMPL; }

 private:
  ~Pipe() = default;

  LONG references_ = 1;
  std::mutex lock_;
  std::condition_variable changed_;
  std::deque<uint8_t> waiting_;
  uint64_t position_ = 0;
  bool ended_ = false;
};

// --- A sentence ---------------------------------------------------------------------------------------------

// What was understood, then what it may have been instead. The first has a capital that the others lack: the same otherwise
// is the same.
void read_result(ISpRecoResult* result, int most, Event& out) {
  std::vector<std::wstring> all;
  const auto add = [&](ISpPhrase* phrase) {
    const std::wstring said = text_of([&](wchar_t** raw) {
      return phrase->GetText(ULONG(SPPR_ALL_ELEMENTS), ULONG(SPPR_ALL_ELEMENTS), TRUE, raw, nullptr);
    });
    const auto same = [&](const std::wstring& other) {
      return CompareStringOrdinal(said.c_str(), int(said.size()), other.c_str(), int(other.size()), TRUE) == CSTR_EQUAL;
    };
    if (said.empty() || std::any_of(all.begin(), all.end(), same)) return;
    SPPHRASE* details = nullptr;
    float confidence = -1;
    if (SUCCEEDED(phrase->GetPhrase(&details)) && details) {
      const float c = details->Rule.SREngineConfidence;
      if (c >= 0 && c <= 1) confidence = c;  // each engine has its own scale
    }
    CoTaskMemFree(details);
    all.push_back(said);
    out.texts.push_back(text::from_wide(said));
    out.confidences.push_back(confidence);
  };
  add(result);
  if (most <= 1 || out.texts.empty()) return;
  std::vector<ISpPhraseAlt*> others(size_t(most), nullptr);
  ULONG count = 0;
  if (FAILED(result->GetAlternates(0, ULONG(SPPR_ALL_ELEMENTS), ULONG(most), others.data(), &count))) return;
  for (size_t i = 0; i < std::min<size_t>(count, others.size()); i++) {
    if (!others[i]) continue;
    if (out.texts.size() < size_t(most)) add(others[i]);
    others[i]->Release();
  }
}

class SapiSession final : public Session {
 public:
  SapiSession(const Request& request, std::wstring token) : request_(request), token_(std::move(token)) {}

  ~SapiSession() override {
    cancel();
    if (thread_.joinable()) thread_.join();
    if (stop_) CloseHandle(stop_);
  }

  // Once the recognizer listens, or cannot.
  Start begin(std::string& why) {
    if (!stop_) return Start::kFailed;
    std::unique_lock<std::mutex> guard(lock_);
    thread_ = std::thread([this] { run(); });
    changed_.wait(guard, [&] { return ready_; });
    why = why_;
    return status_;
  }

  void write(const int16_t* samples, size_t count) override { pipe_->append(samples, count); }
  void end() override { pipe_->end(); }

  void cancel() override {
    {
      std::lock_guard<std::mutex> guard(lock_);
      cancelled_ = true;
      events_.clear();
      changed_.notify_all();
    }
    pipe_->end();
    if (stop_) SetEvent(stop_);
  }

  Event next(int timeout_ms) override {
    std::unique_lock<std::mutex> guard(lock_);
    changed_.wait_for(guard, std::chrono::milliseconds(timeout_ms), [&] { return cancelled_ || !events_.empty(); });
    if (events_.empty()) return {};
    Event event = std::move(events_.front());
    events_.pop_front();
    return event;
  }

 private:
  void queue(Event event) {
    std::lock_guard<std::mutex> guard(lock_);
    if (cancelled_) return;
    events_.push_back(std::move(event));
    changed_.notify_all();
  }

  // Released in the reverse order.
  struct Engine {
    Com<ISpRecognizer> recognizer;
    Com<ISpRecoContext> context;
    Com<ISpRecoGrammar> grammar;
  };

  Start open(Engine& e, std::string& why) {
    Com<ISpObjectToken> token;
    HRESULT hr = create(kInprocRecognizer, e.recognizer);
    if (SUCCEEDED(hr)) hr = create(kToken, token);
    if (FAILED(hr)) return why = failed("SpInprocRecognizer", hr), Start::kFailed;
    hr = token->SetId(nullptr, token_.c_str(), FALSE);
    if (SUCCEEDED(hr)) hr = e.recognizer->SetRecognizer(token.get());
    if (FAILED(hr)) return why = failed("SetRecognizer", hr), Start::kUnavailable;

    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = 1;
    format.nSamplesPerSec = DWORD(request_.sample_rate);
    format.wBitsPerSample = 16;
    format.nBlockAlign = 2;
    format.nAvgBytesPerSec = format.nSamplesPerSec * 2;
    Com<ISpStream> stream;
    hr = create(kStream, stream);
    if (SUCCEEDED(hr)) hr = stream->SetBaseStream(pipe_.get(), kWaveFormat, &format);
    if (SUCCEEDED(hr)) hr = e.recognizer->SetInput(stream.get(), TRUE);  // SAPI converts to the engine's own format
    if (FAILED(hr)) return why = failed("SetInput", hr), Start::kFailed;

    hr = take(e.context, [&](ISpRecoContext** raw) { return e.recognizer->CreateRecoContext(raw); });
    if (SUCCEEDED(hr)) hr = e.context->SetNotifyWin32Event();
    ULONGLONG wanted = SPFEI(SPEI_SOUND_START) | SPFEI(SPEI_SOUND_END) | SPFEI(SPEI_RECOGNITION) | SPFEI(SPEI_FALSE_RECOGNITION) |
                       SPFEI(SPEI_END_SR_STREAM);
    if (request_.hypotheses) wanted |= SPFEI(SPEI_HYPOTHESIS);
    if (SUCCEEDED(hr)) hr = e.context->SetInterest(wanted, wanted);
    if (FAILED(hr)) return why = failed("CreateRecoContext", hr), Start::kFailed;
    if (request_.max_results > 1) e.context->SetMaxAlternates(ULONG(request_.max_results));  // without them: one text

    hr = take(e.grammar, [&](ISpRecoGrammar** raw) { return e.context->CreateGrammar(0, raw); });
    if (SUCCEEDED(hr)) hr = e.grammar->LoadDictation(nullptr, SPLO_STATIC);
    if (FAILED(hr)) return why = failed("LoadDictation", hr), Start::kUnavailable;
    // This starts it. SetRecoState(SPRST_ACTIVE), which it already is, would wait for the reading of the sound, which
    // nobody gives before begin() returns.
    hr = e.grammar->SetDictationState(SPRS_ACTIVE);
    if (FAILED(hr)) return why = failed("SetDictationState", hr), Start::kFailed;
    return Start::kStarted;
  }

  void run() {
    const Apartment apartment;
    Engine engine;
    std::string why = failed("CoInitializeEx", apartment.hr);
    Start status = Start::kFailed;
    if (apartment.usable()) status = open(engine, why);
    {
      std::lock_guard<std::mutex> guard(lock_);
      status_ = status;
      if (status != Start::kStarted) why_ = why;
      ready_ = true;
      changed_.notify_all();
    }
    if (status == Start::kStarted) listen(engine.context.get());
    pipe_->end();  // the engine may be reading
    if (engine.recognizer) engine.recognizer->SetRecoState(SPRST_INACTIVE_WITH_PURGE);
  }

  void listen(ISpRecoContext* context) {
    const HANDLE handles[] = {stop_, context->GetNotifyEventHandle()};
    while (WaitForMultipleObjects(2, handles, FALSE, INFINITE) == WAIT_OBJECT_0 + 1) {
      SPEVENT event{};
      ULONG count = 0;
      while (context->GetEvents(1, &event, &count) == S_OK && count == 1) {
        const bool last = translate(event);
        // SpClearEvent.
        if (event.lParam && (event.elParamType == SPET_LPARAM_IS_OBJECT || event.elParamType == SPET_LPARAM_IS_TOKEN)) {
          reinterpret_cast<IUnknown*>(event.lParam)->Release();
        } else if (event.elParamType == SPET_LPARAM_IS_POINTER || event.elParamType == SPET_LPARAM_IS_STRING) {
          CoTaskMemFree(reinterpret_cast<void*>(event.lParam));
        }
        if (last) return;
      }
    }
  }

  // Whether the stream has ended.
  bool translate(const SPEVENT& event) {
    Event out;
    switch (int(event.eEventId)) {
      case SPEI_SOUND_START:
        out.kind = Kind::kSoundStart;
        break;
      case SPEI_SOUND_END:
        out.kind = Kind::kSoundEnd;
        break;
      case SPEI_HYPOTHESIS:
      case SPEI_RECOGNITION: {
        auto* result = reinterpret_cast<ISpRecoResult*>(event.lParam);
        const bool final = event.eEventId == SPEI_RECOGNITION;
        if (!result) return false;
        read_result(result, final ? request_.max_results : 1, out);
        if (out.texts.empty() && !final) return false;
        out.kind = out.texts.empty() ? Kind::kNoMatch : final ? Kind::kResult : Kind::kHypothesis;
        break;
      }
      case SPEI_FALSE_RECOGNITION:
        out.kind = Kind::kNoMatch;
        break;
      case SPEI_END_SR_STREAM: {
        const HRESULT hr = HRESULT(event.lParam);
        out.kind = FAILED(hr) ? Kind::kFailed : Kind::kStreamEnd;
        if (FAILED(hr)) out.why = failed("SPEI_END_SR_STREAM", hr);
        queue(std::move(out));
        return true;
      }
      default:
        return false;
    }
    queue(std::move(out));
    return false;
  }

  const Request request_;
  const std::wstring token_;
  const Com<Pipe> pipe_{new Pipe()};
  const HANDLE stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  std::thread thread_;
  std::mutex lock_;
  std::condition_variable changed_;
  std::deque<Event> events_;
  Start status_ = Start::kFailed;
  std::string why_;
  bool ready_ = false, cancelled_ = false;
};

}  // namespace

std::vector<Language> windows_languages() {
  const Apartment apartment;
  std::vector<Language> out;
  if (!apartment.usable()) return out;
  for (const Installed& r : installed()) {
    for (const std::string& tag : r.languages) {
      if (std::none_of(out.begin(), out.end(), [&](const Language& l) { return l.tag == tag; })) out.push_back({tag, r.is_default});
    }
  }
  return out;
}

Started windows_start(const Request& request) {
  const Apartment apartment;
  Started out;
  if (!apartment.usable()) {
    out.why = failed("CoInitializeEx", apartment.hr);
    return out;
  }
  out.status = Start::kNoSuchLanguage;
  for (const Installed& r : installed()) {
    if (std::find(r.languages.begin(), r.languages.end(), request.language) == r.languages.end()) continue;
    auto session = std::make_unique<SapiSession>(request, r.id);
    out.status = session->begin(out.why);
    if (out.status == Start::kStarted) out.session = std::move(session);
    break;
  }
  return out;
}

}  // namespace aa::bridge::recognizers
