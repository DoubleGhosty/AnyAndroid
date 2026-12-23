// The image formats other than PNG that Android's decoders read (SkCodec: JPEG, WebP, GIF, BMP,
// ICO, HEIF), decoded by the Windows Imaging Component, which ships these codecs with Windows.
// The first frame, in straight (unpremultiplied) 8-bit sRGB, as SkCodec gives it to
// BitmapFactory and ImageDecoder; no EXIF rotation (BitmapFactory ignores it).

#include "framework-bridge/bridge.h"

#include <cstdint>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <initguid.h>
#include <wincodec.h>
#endif

namespace aa::bridge {

#ifdef _WIN32
namespace {

template <typename T>
struct ComPtr {
  T* p = nullptr;
  ~ComPtr() {
    if (p) p->Release();
  }
  T** out() { return &p; }
  T* operator->() const { return p; }
};

// The MIME type BitmapFactory reports (SkCodec's encoded format); empty for a format Android
// does not decode (TIFF, JPEG XR, DDS…).
const char* mime_of(const GUID& container) {
  if (IsEqualGUID(container, GUID_ContainerFormatJpeg)) return "image/jpeg";
  if (IsEqualGUID(container, GUID_ContainerFormatWebp)) return "image/webp";
  if (IsEqualGUID(container, GUID_ContainerFormatGif)) return "image/gif";
  if (IsEqualGUID(container, GUID_ContainerFormatBmp)) return "image/bmp";
  if (IsEqualGUID(container, GUID_ContainerFormatIco)) return "image/x-ico";
  if (IsEqualGUID(container, GUID_ContainerFormatHeif)) return "image/heif";
  return "";
}

}  // namespace

bool decode_with_platform_codec(const uint8_t* data, size_t size, DecodedImage& out) {
  if (size == 0 || size > 0x7FFFFFFF) return false;
  // Any apartment: the decoders are free-threaded. RPC_E_CHANGED_MODE leaves the thread's own.
  HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  bool balance = SUCCEEDED(init);
  bool ok = false;
  {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapSource> converted;
    GUID container{};
    UINT w = 0, h = 0;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory,
                                   reinterpret_cast<void**>(factory.out()))) &&
        SUCCEEDED(factory->CreateStream(stream.out())) &&
        SUCCEEDED(stream->InitializeFromMemory(const_cast<BYTE*>(data), DWORD(size))) &&
        SUCCEEDED(factory->CreateDecoderFromStream(stream.p, nullptr, WICDecodeMetadataCacheOnDemand,
                                                   decoder.out())) &&
        SUCCEEDED(decoder->GetContainerFormat(&container)) && *mime_of(container) &&
        SUCCEEDED(decoder->GetFrame(0, frame.out())) && SUCCEEDED(frame->GetSize(&w, &h)) && w > 0 && h > 0 &&
        uint64_t(w) * h <= (uint64_t(1) << 28) &&
        SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.p, converted.out()))) {
      out.pixels.assign(size_t(w) * h, 0);
      // BGRA bytes are 0xAARRGGBB little-endian words.
      if (SUCCEEDED(converted->CopyPixels(nullptr, w * 4, UINT(out.pixels.size() * 4),
                                          reinterpret_cast<BYTE*>(out.pixels.data())))) {
        out.width = w, out.height = h, out.mime = mime_of(container);
        ok = true;
      }
    }
  }
  if (balance) CoUninitialize();
  return ok;
}
#else
bool decode_with_platform_codec(const uint8_t*, size_t, DecodedImage&) { return false; }
#endif

}  // namespace aa::bridge
