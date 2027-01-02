// android.graphics.pdf.PdfEditor natives, after PdfEditor.cpp and PdfUtils.cpp of android-17.0.0_r1 (libs/hwui/jni/pdf):
// the same calls of PDFium, that of the system image (/system/lib64/libpdfium.so) run as it is. Without a system image,
// UnsatisfiedLinkError. PdfRenderer needs nothing here: its module brings its own library (native_libraries.cpp).
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>

#include "bionic/bionic.h"
#include "common/log.h"
#include "elf/elf_loader.h"
#include "elf/elf_tls.h"
#include "framework-bridge/internal.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::NativeArgs;
using rt::Runtime;

// fpdfview.h, fpdf_save.h and fs_common: `long` has 64 bits for the library.
struct FileAccess {
  uint64_t length;
  int(AA_SYSV* get_block)(void* param, uint64_t position, unsigned char* out, uint64_t size);
  void* param;
};
struct FileWrite {
  int version;
  int(AA_SYSV* write_block)(FileWrite* self, const void* data, uint64_t size);
  int fd;
};
struct FsMatrix {
  float a, b, c, d, e, f;
};
struct FsRect {
  float left, top, right, bottom;
};
constexpr uint32_t kNoIncremental = 2;
enum { kErrorUnknown = 1, kErrorFile, kErrorFormat, kErrorPassword, kErrorSecurity, kErrorPage };

using Document = void*;
using Page = void*;
using GetBox = int(AA_SYSV*)(Page, float*, float*, float*, float*);
using SetBox = void(AA_SYSV*)(Page, float, float, float, float);

struct Pdfium {
  void(AA_SYSV* init)() = nullptr;
  void(AA_SYSV* destroy)() = nullptr;
  Document(AA_SYSV* load)(FileAccess*, const char* password) = nullptr;
  void(AA_SYSV* close)(Document) = nullptr;
  uint64_t(AA_SYSV* last_error)() = nullptr;
  int(AA_SYSV* page_count)(Document) = nullptr;
  int(AA_SYSV* print_scaling)(Document) = nullptr;
  int(AA_SYSV* save)(Document, FileWrite*, uint32_t flags) = nullptr;
  void(AA_SYSV* delete_page)(Document, int) = nullptr;
  Page(AA_SYSV* load_page)(Document, int) = nullptr;
  void(AA_SYSV* close_page)(Page) = nullptr;
  int(AA_SYSV* page_size)(Document, int, double* width, double* height) = nullptr;
  double(AA_SYSV* page_height)(Page) = nullptr;
  int(AA_SYSV* transform)(Page, const FsMatrix*, const FsRect*) = nullptr;
  GetBox media_box = nullptr, crop_box = nullptr;
  SetBox set_media_box = nullptr, set_crop_box = nullptr;
  bool found = false;
  int open = 0;  // documents, under PdfEditor.sPdfiumLock: the library is initialized while there are some

  explicit Pdfium(Runtime& rt) {
    const auto find = [&](auto& function, const char* name) {
      function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(image_symbol(rt, "libpdfium.so", name));
      return function != nullptr;
    };
    found = find(init, "FPDF_InitLibrary") && find(destroy, "FPDF_DestroyLibrary") && find(load, "FPDF_LoadCustomDocument") &&
            find(close, "FPDF_CloseDocument") && find(last_error, "FPDF_GetLastError") && find(page_count, "FPDF_GetPageCount") &&
            find(print_scaling, "FPDF_VIEWERREF_GetPrintScaling") && find(save, "FPDF_SaveAsCopy") && find(delete_page, "FPDFPage_Delete") &&
            find(load_page, "FPDF_LoadPage") && find(close_page, "FPDF_ClosePage") && find(page_size, "FPDF_GetPageSizeByIndex") &&
            find(page_height, "FPDF_GetPageHeight") && find(transform, "FPDFPage_TransFormWithClip") &&
            find(media_box, "FPDFPage_GetMediaBox") && find(crop_box, "FPDFPage_GetCropBox") &&
            find(set_media_box, "FPDFPage_SetMediaBox") && find(set_crop_box, "FPDFPage_SetCropBox");
  }
};

Pdfium& pdfium(Runtime& rt) {
  static Pdfium p(rt);  // under the GIL
  if (!p.found) rt.throw_new("Ljava/lang/UnsatisfiedLinkError;", "libpdfium.so : absente de l'image système");
  return p;
}

// What the library reads and writes goes through the descriptors of the process, by the shims' own functions.
int read_errno() {
  static const auto location = reinterpret_cast<int*(AA_SYSV*)()>(bionic::lookup("__errno"));
  return *location();
}

int AA_SYSV get_block(void* param, uint64_t position, unsigned char* out, uint64_t size) {
  static const auto pread = reinterpret_cast<int64_t(AA_SYSV*)(int, void*, size_t, int64_t)>(bionic::lookup("pread"));
  if (pread(int(reinterpret_cast<intptr_t>(param)), out, size, int64_t(position)) >= 0) return 1;
  log::error("PdfUtils", "Cannot read from file descriptor. Error:" + std::to_string(read_errno()));
  return 0;
}

int AA_SYSV write_block(FileWrite* self, const void* data, uint64_t size) {
  static const auto write = reinterpret_cast<int64_t(AA_SYSV*)(int, const void*, size_t)>(bionic::lookup("write"));
  constexpr int kEintr = 4;
  const auto* bytes = static_cast<const uint8_t*>(data);
  while (size > 0) {
    const int64_t written = write(self->fd, bytes, size);
    if (written == -1) {
      if (read_errno() == kEintr) continue;
      log::error("PdfEditor", "Cannot write to file descriptor. Error:" + std::to_string(read_errno()));
      return 0;
    }
    size -= uint64_t(written);
    bytes += written;
  }
  return 1;
}

Document document_of(NativeArgs& a) { return reinterpret_cast<Document>(a.i64(0)); }

// Runs `work` in the library's code, without the GIL.
template <typename Work>
void in_library(Runtime& rt, const Work& work) {
  rt.run_blocking([&] {
    elf::attach_thread();
    work();
  });
}

// forwardPdfiumError.
[[noreturn]] void throw_last_error(Runtime& rt, uint64_t error) {
  switch (error) {
    case kErrorFile: rt.throw_new("Ljava/io/IOException;", "file not found or cannot be opened");
    case kErrorFormat: rt.throw_new("Ljava/io/IOException;", "file not in PDF format or corrupted");
    case kErrorPassword: rt.throw_new("Ljava/lang/SecurityException;", "password required or incorrect password");
    case kErrorSecurity: rt.throw_new("Ljava/lang/SecurityException;", "unsupported security scheme");
    case kErrorPage: rt.throw_new("Ljava/io/IOException;", "page not found or content error");
    default: rt.throw_new("Ljava/lang/Exception;", "unknown error " + std::to_string(error));
  }
}

uint64_t open_document(Runtime& rt, NativeArgs& a) {
  Pdfium& p = pdfium(rt);
  FileAccess loader{uint64_t(a.i64(1)), &get_block, reinterpret_cast<void*>(intptr_t(a.i32(0)))};
  Document document = nullptr;
  uint64_t error = 0;
  const bool first = p.open++ == 0;
  in_library(rt, [&] {
    if (first) p.init();
    document = p.load(&loader, nullptr);
    if (!document) error = p.last_error();
  });
  if (document) return rt::ret_long(reinterpret_cast<int64_t>(document));
  if (--p.open == 0) in_library(rt, [&] { p.destroy(); });
  throw_last_error(rt, error);
}

uint64_t close_document(Runtime& rt, NativeArgs& a) {
  Pdfium& p = pdfium(rt);
  const bool last = --p.open == 0;
  in_library(rt, [&] {
    p.close(document_of(a));
    if (last) p.destroy();
  });
  return 0;
}

uint64_t write_document(Runtime& rt, NativeArgs& a) {
  Pdfium& p = pdfium(rt);
  FileWrite writer{1, &write_block, a.i32(2)};
  int saved = 0, error = 0;
  in_library(rt, [&] {
    saved = p.save(document_of(a), &writer, kNoIncremental);
    if (!saved) error = read_errno();
  });
  if (!saved) rt.throw_new("Ljava/io/IOException;", "cannot write to fd. Error: " + std::to_string(error));
  return 0;
}

// Loads the page, runs `work` on it, closes it; IllegalStateException if there is none.
template <typename Work>
void with_page(Runtime& rt, NativeArgs& a, const Work& work) {
  Pdfium& p = pdfium(rt);
  bool opened = false;
  in_library(rt, [&] {
    Page page = p.load_page(document_of(a), a.i32(2));
    if (!page) return;
    opened = true;
    work(p, page);
    p.close_page(page);
  });
  if (!opened) rt.throw_new("Ljava/lang/IllegalStateException;", "cannot open page");
}

uint64_t set_transform_and_clip(Runtime& rt, NativeArgs& a) {
  const skmatrix::Values wanted = skmatrix::of(rt, a.i64(3));
  const FsRect clip{float(a.i32(5)), float(a.i32(6)), float(a.i32(7)), float(a.i32(8))};
  if (wanted[6] != 0 || wanted[7] != 0 || wanted[8] != 1) {
    rt.throw_new("Ljava/lang/IllegalArgumentException;", "transform matrix has perspective. Only affine matrices are allowed.");
  }
  bool sized = true;
  with_page(rt, a, [&](const Pdfium& p, Page page) {
    double width = 0, height = 0;
    sized = p.page_size(document_of(a), a.i32(2), &width, &height) != 0;
    if (!sized) return;
    // The origin of a PDF page is at its bottom left: to our coordinates, the transformation, and back.
    const skmatrix::Values change{1, 0, 0, 0, -1, float(p.page_height(page)), 0, 0, 1};
    skmatrix::Values m = change;
    skmatrix::pre_concat(m, wanted);
    skmatrix::pre_concat(m, change);
    const FsMatrix transform{m[0], m[3], m[1], m[4], m[2], m[5]};
    p.transform(page, &transform, &clip);
  });
  if (!sized) rt.throw_new("Ljava/lang/IllegalStateException;", "cannot get page size");
  return 0;
}

int32_t& int_field(Runtime& rt, Handle object, const char* name) {
  rt::Object& o = rt.nonnull(object, name);
  const rt::Field* f = find_field(o.klass, name, "I");
  if (!f) rt.throw_new("Ljava/lang/NoSuchFieldError;", name);
  return reinterpret_cast<int32_t&>(o.fields.at(f->slot));
}

uint64_t get_page_size(Runtime& rt, NativeArgs& a) {
  double width = 0, height = 0;
  bool sized = false;
  with_page(rt, a, [&](const Pdfium& p, Page) { sized = p.page_size(document_of(a), a.i32(2), &width, &height) != 0; });
  if (!sized) rt.throw_new("Ljava/lang/IllegalStateException;", "cannot get page size");
  int_field(rt, a.h(3), "x") = int32_t(width);
  int_field(rt, a.h(3), "y") = int32_t(height);
  return 0;
}

constexpr const char* kSides[4] = {"left", "top", "right", "bottom"};

template <GetBox Pdfium::*box>
uint64_t get_page_box(Runtime& rt, NativeArgs& a) {
  float values[4] = {};
  bool found = false;
  with_page(rt, a, [&](const Pdfium& p, Page page) { found = (p.*box)(page, &values[0], &values[1], &values[2], &values[3]) != 0; });
  if (!found) return rt::ret_bool(false);
  for (int i = 0; i < 4; ++i) int_field(rt, a.h(3), kSides[i]) = int32_t(values[i]);
  return rt::ret_bool(true);
}

template <SetBox Pdfium::*box>
uint64_t set_page_box(Runtime& rt, NativeArgs& a) {
  float values[4];
  for (int i = 0; i < 4; ++i) values[i] = float(int_field(rt, a.h(3), kSides[i]));
  with_page(rt, a, [&](const Pdfium& p, Page page) { (p.*box)(page, values[0], values[1], values[2], values[3]); });
  return 0;
}

}  // namespace

void register_framework_pdf(rt::NativeRegistry& r) {
  const char* editor = "Landroid/graphics/pdf/PdfEditor;";
  r.bind(editor, "nativeOpen", "(IJ)J", &open_document);
  r.bind(editor, "nativeClose", "(J)V", &close_document);
  r.bind(editor, "nativeGetPageCount", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int count = 0;
    in_library(rt, [&, &p = pdfium(rt)] { count = p.page_count(document_of(a)); });
    return rt::ret_int(count);
  });
  r.bind(editor, "nativeRemovePage", "(JI)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int count = 0;
    in_library(rt, [&, &p = pdfium(rt)] {
      p.delete_page(document_of(a), a.i32(2));
      count = p.page_count(document_of(a));
    });
    return rt::ret_int(count);
  });
  r.bind(editor, "nativeWrite", "(JI)V", &write_document);
  r.bind(editor, "nativeSetTransformAndClip", "(JIJIIII)V", &set_transform_and_clip);
  r.bind(editor, "nativeGetPageSize", "(JILandroid/graphics/Point;)V", &get_page_size);
  r.bind(editor, "nativeScaleForPrinting", "(J)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    bool scaling = false;
    in_library(rt, [&, &p = pdfium(rt)] { scaling = p.print_scaling(document_of(a)) != 0; });
    return rt::ret_bool(scaling);
  });
  r.bind(editor, "nativeGetPageMediaBox", "(JILandroid/graphics/Rect;)Z", &get_page_box<&Pdfium::media_box>);
  r.bind(editor, "nativeSetPageMediaBox", "(JILandroid/graphics/Rect;)V", &set_page_box<&Pdfium::set_media_box>);
  r.bind(editor, "nativeGetPageCropBox", "(JILandroid/graphics/Rect;)Z", &get_page_box<&Pdfium::crop_box>);
  r.bind(editor, "nativeSetPageCropBox", "(JILandroid/graphics/Rect;)V", &set_page_box<&Pdfium::set_crop_box>);
}

}  // namespace aa::bridge
