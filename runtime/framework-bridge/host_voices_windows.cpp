// Windows' own voices: see host_voices.h.
//
// Windows.Media.SpeechSynthesis: a text becomes a WAV stream, and nothing is played. The sense of the calls is that of
// Microsoft's reference: SpeakingRate 0.5 to 6, AudioPitch 0 to 2, and SpeechCue's positions in the input, whose last one
// is that of the last character of the word, on the track labelled "SpeechWord".
//
// No automatic test may depend on the voices of the PC (by hand: tools/dev/try-voices.sh).
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <windows.h>
// After windows.h.
#include <asyncinfo.h>
#include <objidl.h>
#include <roapi.h>
#include <shcore.h>
#include <windows.foundation.h>
#include <windows.media.speechsynthesis.h>
#include <winstring.h>

#include "common/log.h"
#include "common/text.h"
#include "framework-bridge/host_voices.h"

namespace aa::bridge::voices {

// What the headers of MinGW do not have, by its ABI: the order of the methods is that of Windows' metadata. Not in an
// unnamed namespace: GCC would see that no class of this file implements them, and drop the calls.
namespace abi {

struct Span {
  INT64 ticks;
};

template <typename T>
struct View : public IInspectable {
  virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 index, T** item) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32* size) = 0;
};

struct Number : public IInspectable {  // IReference<INT32>
  virtual HRESULT STDMETHODCALLTYPE get_Value(INT32* value) = 0;
};

struct MediaCue : public IInspectable {
  virtual HRESULT STDMETHODCALLTYPE put_StartTime(Span value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_StartTime(Span* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE put_Duration(Span value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_Duration(Span* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE put_Id(HSTRING value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_Id(HSTRING* value) = 0;
};

struct SpeechCue : public IInspectable {
  virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE put_Text(HSTRING value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_StartPositionInInput(Number** value) = 0;
  virtual HRESULT STDMETHODCALLTYPE put_StartPositionInInput(Number* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_EndPositionInInput(Number** value) = 0;
  virtual HRESULT STDMETHODCALLTYPE put_EndPositionInInput(Number* value) = 0;
};

struct MediaTrack : public IInspectable {
  virtual HRESULT STDMETHODCALLTYPE get_Id(HSTRING* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_Language(HSTRING* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_TrackKind(INT32* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE put_Label(HSTRING value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_Label(HSTRING* value) = 0;
};

struct TimedMetadataTrack : public IInspectable {
  virtual HRESULT STDMETHODCALLTYPE add_CueEntered(IUnknown* handler, INT64* token) = 0;
  virtual HRESULT STDMETHODCALLTYPE remove_CueEntered(INT64 token) = 0;
  virtual HRESULT STDMETHODCALLTYPE add_CueExited(IUnknown* handler, INT64* token) = 0;
  virtual HRESULT STDMETHODCALLTYPE remove_CueExited(INT64 token) = 0;
  virtual HRESULT STDMETHODCALLTYPE add_TrackFailed(IUnknown* handler, INT64* token) = 0;
  virtual HRESULT STDMETHODCALLTYPE remove_TrackFailed(INT64 token) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_Cues(View<MediaCue>** value) = 0;
};

struct TimedMetadataTrackProvider : public IInspectable {
  virtual HRESULT STDMETHODCALLTYPE get_TimedMetadataTracks(View<TimedMetadataTrack>** value) = 0;
};

}  // namespace abi

namespace {

using namespace abi;
namespace speech = ABI::Windows::Media::SpeechSynthesis;
namespace foundation = ABI::Windows::Foundation;

using Operation = foundation::IAsyncOperation<speech::SpeechSynthesisStream*>;
using VoiceView = foundation::Collections::IVectorView<speech::VoiceInformation*>;

constexpr IID kSpeechCue = {0xAEE254DC, 0x1725, 0x4BAD, {0x80, 0x43, 0xA9, 0x84, 0x99, 0xB0, 0x17, 0xA2}};
constexpr IID kMediaTrack = {0x03E1FAFC, 0xC931, 0x491A, {0xB4, 0x6B, 0xC1, 0x0E, 0xE8, 0xC2, 0x56, 0xB7}};
constexpr IID kTrackProvider = {0x3B7F2024, 0xF74E, 0x4ADE, {0x93, 0xC5, 0x21, 0x9D, 0xA0, 0x5B, 0x68, 0x56}};

constexpr wchar_t kSynthesizer[] = L"Windows.Media.SpeechSynthesis.SpeechSynthesizer";
constexpr wchar_t kWordTrack[] = L"SpeechWord";
// Far above the 4000 characters of TextToSpeech.getMaxSpeechInputLength: about 35 minutes of 16-bit stereo at 48 kHz.
constexpr size_t kMaxBytes = size_t(400) << 20;
// A text of that length takes seconds; this is a synthesizer that no longer answers.
constexpr ULONGLONG kLongestMs = 120'000;
constexpr DWORD kPollMs = 5;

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
HRESULT query(IUnknown* object, const IID& id, Com<T>& out) {
  return take(out, [&](T** raw) { return object->QueryInterface(id, reinterpret_cast<void**>(raw)); });
}

struct Apartment {
  bool entered = SUCCEEDED(RoInitialize(RO_INIT_MULTITHREADED));
  ~Apartment() {
    if (entered) RoUninitialize();
  }
};

struct Name {
  Name() = default;
  Name(const wchar_t* text, size_t size) { WindowsCreateString(text, UINT32(size), &value); }
  explicit Name(const std::wstring& text) : Name(text.data(), text.size()) {}
  ~Name() { WindowsDeleteString(value); }
  Name(const Name&) = delete;
  Name& operator=(const Name&) = delete;
  std::wstring text() const {
    UINT32 size = 0;
    const wchar_t* chars = WindowsGetStringRawBuffer(value, &size);
    return std::wstring(chars, size);
  }
  HSTRING value = nullptr;
};

// An object of Windows that is closed before it is released.
struct Closing {
  IUnknown* object;
  ~Closing() {
    Com<foundation::IClosable> closable;
    if (object && SUCCEEDED(query(object, __uuidof(foundation::IClosable), closable))) closable->Close();
  }
};

// Never the text.
std::string failed(const char* step, HRESULT hr) {
  char out[120];
  std::snprintf(out, sizeof out, "%s : 0x%08lx", step, static_cast<unsigned long>(hr));
  return out;
}

HRESULT all_voices(Com<speech::IInstalledVoicesStatic>& statics, Com<VoiceView>& all) {
  const Name type{std::wstring(kSynthesizer)};
  const HRESULT hr = take(statics, [&](speech::IInstalledVoicesStatic** raw) {
    return RoGetActivationFactory(type.value, __uuidof(speech::IInstalledVoicesStatic), reinterpret_cast<void**>(raw));
  });
  return FAILED(hr) ? hr : take(all, [&](VoiceView** raw) { return statics->get_AllVoices(raw); });
}

std::wstring id_of(speech::IVoiceInformation* voice) {
  Name id;
  return SUCCEEDED(voice->get_Id(&id.value)) ? id.text() : std::wstring();
}

HRESULT find_voice(const std::wstring& id, Com<speech::IVoiceInformation>& out) {
  Com<speech::IInstalledVoicesStatic> statics;
  Com<VoiceView> all;
  const HRESULT hr = all_voices(statics, all);
  if (FAILED(hr)) return hr;
  UINT32 count = 0;
  all->get_Size(&count);
  for (UINT32 i = 0; i < count; i++) {
    Com<speech::IVoiceInformation> voice;
    if (FAILED(take(voice, [&](speech::IVoiceInformation** raw) { return all->GetAt(i, raw); }))) continue;
    if (id_of(voice.get()) == id) {
      out = std::move(voice);
      break;
    }
  }
  return S_OK;
}

// The rate and the pitch need Windows 10 1709, the moments of the words 1703.
Status set_options(speech::ISpeechSynthesizer* synthesizer, const Request& request, bool& words, std::string& why) {
  words = false;
  Com<speech::ISpeechSynthesizer2> second;
  Com<speech::ISpeechSynthesizerOptions> options;
  Com<speech::ISpeechSynthesizerOptions2> prosody;
  if (SUCCEEDED(query(synthesizer, __uuidof(speech::ISpeechSynthesizer2), second)) &&
      SUCCEEDED(take(options, [&](speech::ISpeechSynthesizerOptions** raw) { return second->get_Options(raw); }))) {
    words = SUCCEEDED(options->put_IncludeWordBoundaryMetadata(TRUE));
    query(options.get(), __uuidof(speech::ISpeechSynthesizerOptions2), prosody);
  }
  if (!prosody) return request.rate == 1 && request.pitch == 1 ? Status::kDone : Status::kUnsupported;
  HRESULT hr = prosody->put_SpeakingRate(request.rate);
  if (SUCCEEDED(hr)) hr = prosody->put_AudioPitch(request.pitch);
  if (SUCCEEDED(hr)) return Status::kDone;
  why = failed("SpeechSynthesizerOptions", hr);
  return Status::kFailed;
}

// Until the operation has ended; kCancelled when nobody wants it any more.
Status finish(IUnknown* operation, const std::function<bool()>& cancelled, std::string& why) {
  Com<IAsyncInfo> info;
  HRESULT hr = query(operation, __uuidof(IAsyncInfo), info);
  const ULONGLONG start = GetTickCount64();
  while (SUCCEEDED(hr)) {
    AsyncStatus status = AsyncStatus::Started;
    if (hr = info->get_Status(&status); FAILED(hr)) break;
    if (status == AsyncStatus::Completed) return Status::kDone;
    if (status == AsyncStatus::Canceled) return Status::kCancelled;
    if (status == AsyncStatus::Error) {
      hr = E_FAIL;
      if (FAILED(info->get_ErrorCode(&hr)) || SUCCEEDED(hr)) hr = E_FAIL;
      break;
    }
    if (cancelled()) {
      info->Cancel();
      return Status::kCancelled;
    }
    if (GetTickCount64() - start >= kLongestMs) {
      info->Cancel();
      hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
      break;
    }
    Sleep(kPollMs);
  }
  why = failed("SynthesizeTextToStreamAsync", hr);
  return Status::kFailed;
}

HRESULT read_all(IUnknown* stream, std::vector<uint8_t>& out) {
  Com<IStream> bytes;
  HRESULT hr = take(bytes, [&](IStream** raw) { return CreateStreamOverRandomAccessStream(stream, IID_PPV_ARGS(raw)); });
  std::vector<uint8_t> chunk(64 * 1024);
  while (SUCCEEDED(hr)) {
    ULONG read = 0;
    hr = bytes->Read(chunk.data(), ULONG(chunk.size()), &read);
    if (FAILED(hr) || read == 0) break;
    if (out.size() + read > kMaxBytes) return E_OUTOFMEMORY;
    out.insert(out.end(), chunk.begin(), chunk.begin() + read);
  }
  return hr;
}

bool value_of(const Com<Number>& number, INT32& out) { return number && SUCCEEDED(number->get_Value(&out)); }

void read_cues(View<MediaCue>* cues, std::vector<Word>& out) {
  UINT32 count = 0;
  cues->get_Size(&count);
  for (UINT32 i = 0; i < count; i++) {
    Com<MediaCue> cue;
    Com<SpeechCue> said;
    Com<Number> first, last;
    Span start{};
    INT32 from = 0, to = 0;
    if (FAILED(take(cue, [&](MediaCue** raw) { return cues->GetAt(i, raw); })) || FAILED(cue->get_StartTime(&start)) ||
        FAILED(query(cue.get(), kSpeechCue, said))) {
      continue;
    }
    take(first, [&](Number** raw) { return said->get_StartPositionInInput(raw); });
    take(last, [&](Number** raw) { return said->get_EndPositionInInput(raw); });
    if (value_of(first, from) && value_of(last, to)) out.push_back({start.ticks, from, to + 1});
  }
}

// None when Windows gives none.
void read_words(IUnknown* stream, std::vector<Word>& out) {
  Com<TimedMetadataTrackProvider> provider;
  Com<View<TimedMetadataTrack>> tracks;
  if (FAILED(query(stream, kTrackProvider, provider)) ||
      FAILED(take(tracks, [&](View<TimedMetadataTrack>** raw) { return provider->get_TimedMetadataTracks(raw); }))) {
    return;
  }
  UINT32 count = 0;
  tracks->get_Size(&count);
  for (UINT32 i = 0; i < count; i++) {
    Com<TimedMetadataTrack> track;
    Com<MediaTrack> media;
    Com<View<MediaCue>> cues;
    Name label;
    if (SUCCEEDED(take(track, [&](TimedMetadataTrack** raw) { return tracks->GetAt(i, raw); })) &&
        SUCCEEDED(query(track.get(), kMediaTrack, media)) && SUCCEEDED(media->get_Label(&label.value)) && label.text() == kWordTrack &&
        SUCCEEDED(take(cues, [&](View<MediaCue>** raw) { return track->get_Cues(raw); }))) {
      read_cues(cues.get(), out);
    }
  }
}

Status say(const Request& request, const std::function<bool()>& cancelled, Speech& out) {
  Com<speech::IVoiceInformation> voice;
  HRESULT hr = find_voice(text::to_wide(request.voice), voice);
  if (FAILED(hr)) {
    out.why = failed("SpeechSynthesizer.AllVoices", hr);
    return Status::kFailed;
  }
  if (!voice) return Status::kNoSuchVoice;

  const Name type{std::wstring(kSynthesizer)};
  Com<IInspectable> instance;
  Com<speech::ISpeechSynthesizer> synthesizer;
  hr = take(instance, [&](IInspectable** raw) { return RoActivateInstance(type.value, raw); });
  const Closing closing{instance.get()};
  if (SUCCEEDED(hr)) hr = query(instance.get(), __uuidof(speech::ISpeechSynthesizer), synthesizer);
  if (SUCCEEDED(hr)) hr = synthesizer->put_Voice(voice.get());
  if (FAILED(hr)) {
    out.why = failed("SpeechSynthesizer", hr);
    return Status::kFailed;
  }
  bool words = false;
  if (const Status status = set_options(synthesizer.get(), request, words, out.why); status != Status::kDone) return status;

  const Name input(reinterpret_cast<const wchar_t*>(request.text.data()), request.text.size());
  Com<Operation> operation;
  hr = take(operation, [&](Operation** raw) { return synthesizer->SynthesizeTextToStreamAsync(input.value, raw); });
  if (FAILED(hr)) {
    out.why = failed("SynthesizeTextToStreamAsync", hr);
    return Status::kFailed;
  }
  if (const Status status = finish(operation.get(), cancelled, out.why); status != Status::kDone) return status;
  Com<speech::ISpeechSynthesisStream> stream;
  hr = take(stream, [&](speech::ISpeechSynthesisStream** raw) { return operation->GetResults(raw); });
  const Closing closing_stream{stream.get()};
  if (SUCCEEDED(hr)) hr = read_all(stream.get(), out.wav);
  if (FAILED(hr)) {
    out.why = failed("SpeechSynthesisStream", hr);
    return Status::kFailed;
  }
  if (words) read_words(stream.get(), out.words);
  return cancelled() ? Status::kCancelled : Status::kDone;
}

}  // namespace

std::vector<Voice> windows_voices() {
  const Apartment apartment;
  std::vector<Voice> out;
  Com<speech::IInstalledVoicesStatic> statics;
  Com<VoiceView> all;
  if (const HRESULT hr = all_voices(statics, all); FAILED(hr)) {
    // A Windows without the synthesizer (Server Core, wine) has no voices.
    if (hr != REGDB_E_CLASSNOTREG) aa::log::print_error("[AnyAndroid] voix : Windows, %s\n", failed("AllVoices", hr).c_str());
    return out;
  }
  Com<speech::IVoiceInformation> preferred;
  std::wstring preferred_id;
  if (SUCCEEDED(take(preferred, [&](speech::IVoiceInformation** raw) { return statics->get_DefaultVoice(raw); }))) {
    preferred_id = id_of(preferred.get());
  }
  UINT32 count = 0;
  all->get_Size(&count);
  for (UINT32 i = 0; i < count; i++) {
    Com<speech::IVoiceInformation> voice;
    if (FAILED(take(voice, [&](speech::IVoiceInformation** raw) { return all->GetAt(i, raw); }))) continue;
    Name name, language;
    auto gender = speech::VoiceGender_Male;
    const std::wstring id = id_of(voice.get());
    voice->get_DisplayName(&name.value);
    voice->get_Language(&language.value);
    voice->get_Gender(&gender);
    if (id.empty() || language.text().empty()) continue;  // can neither be chosen nor offered
    out.push_back({text::from_wide(id), text::from_wide(name.text()), text::from_wide(language.text()), gender == speech::VoiceGender_Female, id == preferred_id});
  }
  return out;
}

Speech windows_synthesize(const Request& request, const std::function<bool()>& cancelled) {
  const Apartment apartment;
  Speech out;
  out.status = say(request, cancelled, out);
  if (out.status != Status::kDone) {
    out.wav.clear();
    out.words.clear();
  }
  return out;
}

}  // namespace aa::bridge::voices
