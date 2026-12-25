// The image formats other than PNG that Android's decoders read, and Bitmap.compress's encoders (SkCodec: JPEG, WebP, GIF, BMP,
// ICO, HEIF), decoded by the Windows Imaging Component, which ships these codecs with Windows.
// The first frame, in straight (unpremultiplied) 8-bit sRGB, as SkCodec gives it to
// BitmapFactory and ImageDecoder; no EXIF rotation (BitmapFactory ignores it).

#include "framework-bridge/bridge.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <initguid.h>
#include <objbase.h>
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

std::string& last_error() {
  static thread_local std::string error;
  return error;
}

std::string hex32(uint32_t v) {
  static const char digits[] = "0123456789ABCDEF";
  std::string s(8, '0');
  for (int i = 7; i >= 0; --i, v >>= 4) s[size_t(i)] = digits[v & 0xF];
  return s;
}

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

bool decode_with_platform_codec(const uint8_t* data, size_t size, DecodedImage& out, bool bounds_only) {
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
    // The step that failed and its HRESULT, for platform_codec_last_error.
    auto step = [](int n, HRESULT hr) {
      if (FAILED(hr)) last_error() = "étape " + std::to_string(n) + " : HRESULT 0x" + hex32(uint32_t(hr));
      return SUCCEEDED(hr);
    };
    last_error().clear();
    if (step(1, CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory,
                                 reinterpret_cast<void**>(factory.out()))) &&
        step(2, factory->CreateStream(stream.out())) &&
        step(3, stream->InitializeFromMemory(const_cast<BYTE*>(data), DWORD(size))) &&
        step(4, factory->CreateDecoderFromStream(stream.p, nullptr, WICDecodeMetadataCacheOnDemand,
                                                 decoder.out())) &&
        step(5, decoder->GetContainerFormat(&container)) && *mime_of(container) &&
        step(6, decoder->GetFrame(0, frame.out())) && step(7, frame->GetSize(&w, &h)) && w > 0 && h > 0 &&
        uint64_t(w) * h <= (uint64_t(1) << 28)) {
      if (bounds_only) {
        out.width = w, out.height = h, out.mime = mime_of(container);
        ok = true;
      }
    }
    if (!ok && w > 0 && h > 0 && uint64_t(w) * h <= (uint64_t(1) << 28) &&
        step(8, WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.p, converted.out()))) {
      out.pixels.assign(size_t(w) * h, 0);
      // BGRA bytes are 0xAARRGGBB little-endian words.
      if (step(9, converted->CopyPixels(nullptr, w * 4, UINT(out.pixels.size() * 4),
                                        reinterpret_cast<BYTE*>(out.pixels.data())))) {
        out.width = w, out.height = h, out.mime = mime_of(container);
        ok = true;
      }
    }
  }
  if (balance) CoUninitialize();
  return ok;
}

std::string platform_codec_last_error() { return last_error(); }

bool platform_codec_available(const char* mime) {
  // WebP: a 4x2 lossless image actually decoded, the creation of a listed decoder not proving
  // that it works everywhere.
  if (std::strcmp(mime, "image/webp") == 0) {
    static const uint8_t kSample[] = {82, 73, 70, 70, 32, 0, 0, 0, 87, 69, 66, 80, 86, 80, 56, 76, 19, 0, 0, 0,
                                      47, 3, 64, 0, 16, 15, 16, 251, 63, 255, 15, 252, 143, 10, 101, 136, 232, 127,
                                      0, 0};
    DecodedImage probe;
    return decode_with_platform_codec(kSample, sizeof kSample, probe);
  }
  HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  bool balance = SUCCEEDED(init);
  bool found = false;
  {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IEnumUnknown> components;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory,
                                   reinterpret_cast<void**>(factory.out()))) &&
        SUCCEEDED(factory->CreateComponentEnumerator(WICDecoder, WICComponentEnumerateDefault, components.out()))) {
      IUnknown* item = nullptr;
      ULONG got = 0;
      while (!found && components->Next(1, &item, &got) == S_OK && got == 1) {
        ComPtr<IWICBitmapDecoderInfo> info;
        GUID container{};
        if (SUCCEEDED(item->QueryInterface(IID_IWICBitmapDecoderInfo, reinterpret_cast<void**>(info.out()))) &&
            SUCCEEDED(info->GetContainerFormat(&container)) && std::strcmp(mime_of(container), mime) == 0) {
          // Registered is not enough: Windows Server lists a WebP decoder that fails to initialize
          // (WINCODEC_ERR_COMPONENTINITIALIZEFAILURE), so the decoder must be created.
          ComPtr<IWICBitmapDecoder> instance;
          found = SUCCEEDED(info->CreateInstance(instance.out()));
        }
        item->Release();
      }
    }
  }
  if (balance) CoUninitialize();
  return found;
}

std::vector<uint8_t> encode_with_platform_codec(EncodedFormat format, int32_t quality, uint32_t width, uint32_t height,
                                                const uint32_t* argb) {
  std::vector<uint8_t> out;
  if (width == 0 || height == 0 || uint64_t(width) * height > (uint64_t(1) << 28)) return out;
  bool jpeg = format == EncodedFormat::kJpeg;
  // 32bppBGRA (0xAARRGGBB words) for PNG; 24bppBGR rows, padded to 4 bytes, for JPEG.
  UINT stride = jpeg ? (width * 3 + 3) & ~3u : width * 4;
  std::vector<uint8_t> pixels(size_t(stride) * height);
  for (uint32_t y = 0; y < height; ++y) {
    uint8_t* row = pixels.data() + size_t(stride) * y;
    for (uint32_t x = 0; x < width; ++x) {
      uint32_t c = argb[size_t(y) * width + x];
      if (jpeg) {
        uint32_t a = c >> 24;
        for (int i = 0; i < 3; ++i) row[3 * x + i] = uint8_t((((c >> (8 * i)) & 0xFF) * a + 127) / 255);
      } else {
        std::memcpy(row + 4 * x, &c, 4);
      }
    }
  }
  HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  bool balance = SUCCEEDED(init);
  {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    WICPixelFormatGUID pixel_format = jpeg ? GUID_WICPixelFormat24bppBGR : GUID_WICPixelFormat32bppBGRA;
    WICPixelFormatGUID wanted = pixel_format;
    bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory,
                                         reinterpret_cast<void**>(factory.out()))) &&
              SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, stream.out())) &&
              SUCCEEDED(factory->CreateEncoder(jpeg ? GUID_ContainerFormatJpeg : GUID_ContainerFormatPng, nullptr,
                                               encoder.out())) &&
              SUCCEEDED(encoder->Initialize(stream.p, WICBitmapEncoderNoCache)) &&
              SUCCEEDED(encoder->CreateNewFrame(frame.out(), options.out()));
    if (ok && jpeg) {
      PROPBAG2 name{};
      name.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
      VARIANT value;
      VariantInit(&value);
      value.vt = VT_R4;
      value.fltVal = float(std::clamp(quality, 0, 100)) / 100.0f;
      ok = SUCCEEDED(options->Write(1, &name, &value));
    }
    ok = ok && SUCCEEDED(frame->Initialize(options.p)) && SUCCEEDED(frame->SetSize(width, height)) &&
         SUCCEEDED(frame->SetPixelFormat(&pixel_format)) && IsEqualGUID(pixel_format, wanted) &&
         SUCCEEDED(frame->WritePixels(height, stride, UINT(pixels.size()), pixels.data())) &&
         SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
    HGLOBAL memory = nullptr;
    if (ok && SUCCEEDED(GetHGlobalFromStream(stream.p, &memory))) {
      STATSTG stat{};
      if (SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME))) {
        if (const void* bytes = GlobalLock(memory)) {
          const uint8_t* begin = static_cast<const uint8_t*>(bytes);
          out.assign(begin, begin + size_t(stat.cbSize.QuadPart));
          GlobalUnlock(memory);
        }
      }
    }
  }
  if (balance) CoUninitialize();
  return out;
}
#else
bool decode_with_platform_codec(const uint8_t*, size_t, DecodedImage&, bool) { return false; }
bool platform_codec_available(const char*) { return false; }
std::string platform_codec_last_error() { return {}; }
std::vector<uint8_t> encode_with_platform_codec(EncodedFormat, int32_t, uint32_t, uint32_t, const uint32_t*) {
  return {};
}
#endif

}  // namespace aa::bridge
