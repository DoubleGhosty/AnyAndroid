// Media Foundation loaded at run time (media_foundation.h).
#ifdef _WIN32
#include "framework-bridge/media_foundation.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace aa::bridge::media {

std::string hresult(HRESULT hr) {
  char text[16];
  std::snprintf(text, sizeof text, "0x%08lX", static_cast<unsigned long>(hr));
  return text;
}

namespace {

template <typename F>
F proc(HMODULE module, const char* name) {
  return reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(module, name)));
}

}  // namespace

const MfApi& mf() {
  static const MfApi api = [] {
    MfApi a;
    // AA_NO_MEDIA_FOUNDATION=1: as on a Windows without it (the CI's Windows Server), to check
    // that the tests skip there.
    if (const char* off = std::getenv("AA_NO_MEDIA_FOUNDATION"); off && *off && std::strcmp(off, "0") != 0) {
      a.error = "Media Foundation désactivée (AA_NO_MEDIA_FOUNDATION)";
      return a;
    }
    HMODULE dll = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) {
      a.error = "Media Foundation absente (mfplat.dll introuvable)";
      return a;
    }
    auto startup = proc<decltype(&::MFStartup)>(dll, "MFStartup");
    a.enum_ex = proc<decltype(&::MFTEnumEx)>(dll, "MFTEnumEx");
    a.create_media_type = proc<decltype(&::MFCreateMediaType)>(dll, "MFCreateMediaType");
    a.create_sample = proc<decltype(&::MFCreateSample)>(dll, "MFCreateSample");
    a.create_memory_buffer = proc<decltype(&::MFCreateMemoryBuffer)>(dll, "MFCreateMemoryBuffer");
    if (!startup || !a.enum_ex || !a.create_media_type || !a.create_sample || !a.create_memory_buffer) {
      a.error = "Media Foundation incomplète (fonctions de mfplat.dll absentes)";
      return a;
    }
    // The transforms are free-threaded COM objects used from any thread of the process (the
    // codec's natives run on the application's threads): the multithreaded apartment is kept
    // alive for them, which also puts the threads without COM in it.
    CO_MTA_USAGE_COOKIE cookie = nullptr;
    HRESULT hr = CoIncrementMTAUsage(&cookie);
    if (FAILED(hr)) {
      a.error = "apartement COM multithread indisponible : HRESULT " + hresult(hr);
      return a;
    }
    hr = startup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hr)) {
      a.error = "MFStartup a échoué : HRESULT " + hresult(hr);
      return a;
    }
    a.ok = true;  // never shut down: decoders may live until the process ends
    return a;
  }();
  return api;
}

}  // namespace aa::bridge::media
#endif
