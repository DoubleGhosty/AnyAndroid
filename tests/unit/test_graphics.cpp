// Graphics natives of framework.jar (G3): Path's SkPath model, Paint's
// property store and the style rules of fonts and typefaces (HWUI, minikin).
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <memory>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include "dex-engine/dex_file.h"
#include "dex-engine/runtime.h"
#include "dex_writer.h"
#include "font_builder.h"
#include "framework-bridge/bridge.h"
#include "framework-bridge/hardware_buffer.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/native_memory.h"
#include "framework-bridge/skia_bridge.h"
#include "framework-bridge/surface_layers.h"
#include "smali.h"
#include "test.h"
#include "third_party/miniz/miniz.h"

using namespace aa;

namespace {

const char* kBootClasses[] = {
    R"(
.class public Landroid/graphics/RectF;
.super Ljava/lang/Object;
.field public left:F
.field public top:F
.field public right:F
.field public bottom:F
)",
    R"(
.class public Ljava/nio/Buffer;
.super Ljava/lang/Object;
.field address:J
.field capacity:I
)",
    R"(
.class public Landroid/graphics/Typeface;
.super Ljava/lang/Object;
.field public static final DEFAULT:Landroid/graphics/Typeface;
)",
    R"(
.class public Landroid/graphics/Rect;
.super Ljava/lang/Object;
.field public left:I
.field public top:I
.field public right:I
.field public bottom:I
.method public void <init>(IIII)V
.registers 5
iput p1, p0, Landroid/graphics/Rect;->left:I
iput p2, p0, Landroid/graphics/Rect;->top:I
iput p3, p0, Landroid/graphics/Rect;->right:I
iput p4, p0, Landroid/graphics/Rect;->bottom:I
return-void
.end method
)",
    R"(
.class public Landroid/graphics/NinePatch;
.super Ljava/lang/Object;
)",
    R"(
.class public Landroid/graphics/NinePatch$InsetStruct;
.super Ljava/lang/Object;
.method public void <init>(IIIIIIIIFIF)V
.registers 12
return-void
.end method
)",
    R"(
.class public Landroid/graphics/ColorSpace;
.super Ljava/lang/Object;
)",
    R"(
.class public Landroid/graphics/Bitmap;
.super Ljava/lang/Object;
.field public mNativePtr:J
.field public mWidth:I
.field public mHeight:I
.field public mDensity:I
.field public mIsMutable:Z
.field public mNinePatchChunk:[B
.field public mNinePatchInsets:Landroid/graphics/NinePatch$InsetStruct;
.method void <init>(JIIIZ[BLandroid/graphics/NinePatch$InsetStruct;)V
.registers 9
iput-wide p1, p0, Landroid/graphics/Bitmap;->mNativePtr:J
return-void
.end method
)",
    R"(
.class public Landroid/graphics/ImageDecoder$Source;
.super Ljava/lang/Object;
)",
    R"(
.class public Landroid/graphics/ImageDecoder;
.super Ljava/lang/Object;
.field public mNativePtr:J
.field public mWidth:I
.field public mHeight:I
.field public mNinePatchChunk:[B
.field public mOpticalInsets:Landroid/graphics/Rect;
.field public mOutlineInsets:Landroid/graphics/Rect;
.field public mOutlineRadius:F
.field public mOutlineAlpha:I
.method void <init>(JIIZZLjava/lang/String;Landroid/graphics/ColorSpace;Landroid/graphics/Rect;)V
.registers 10
iput-wide p1, p0, Landroid/graphics/ImageDecoder;->mNativePtr:J
return-void
.end method
)",
    R"(
.class public Landroid/graphics/Region;
.super Ljava/lang/Object;
.field public mNativeRegion:J
)",
    R"(
.class public Landroid/util/Size;
.super Ljava/lang/Object;
.field public mWidth:I
.field public mHeight:I
.method public void <init>(II)V
.registers 3
iput p1, p0, Landroid/util/Size;->mWidth:I
iput p2, p0, Landroid/util/Size;->mHeight:I
return-void
.end method
)",
};

struct Vm {
  std::unique_ptr<dex::DexFile> boot;
  bridge::NullHost host;
  std::unique_ptr<rt::Runtime> rt;
  std::unique_ptr<rt::Runtime::Scope> scope;

  Vm() {
    std::vector<tool::ClassDef> b;
    for (const char* s : kBootClasses) b.push_back(tool::assemble_smali(s, "boot.smali"));
    boot = dex::DexFile::open(tool::write_dex(b), "core-test.jar!classes.dex");
    rt = std::make_unique<rt::Runtime>();
    rt->add_boot_dex(boot.get());
    bridge::install(rt->registry(), host);
    scope = std::make_unique<rt::Runtime::Scope>(*rt, "test");
  }
  ~Vm() {
    scope.reset();
    rt.reset();
  }
};

// Native call arguments, in 32-bit words as the interpreter passes them.
struct Args {
  std::vector<uint32_t> w;
  Args& j(int64_t v) {
    w.push_back(uint32_t(v));
    w.push_back(uint32_t(uint64_t(v) >> 32));
    return *this;
  }
  Args& i(int32_t v) {
    w.push_back(uint32_t(v));
    return *this;
  }
  Args& z(bool v) {
    w.push_back(v ? 1 : 0);
    return *this;
  }
  Args& f(float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    w.push_back(bits);
    return *this;
  }
  Args& h(rt::Handle v) {
    w.push_back(v);
    return *this;
  }
};

uint64_t call(rt::Runtime& rt, const char* cls, const char* name, const char* sig, Args args = {}) {
  const rt::NativeBinding* b = rt.registry().binding(cls, name, sig);
  CHECK(b != nullptr);
  rt::NativeArgs a(rt, args.w.data(), uint32_t(args.w.size()));
  return b->fn(rt, a);
}

template <typename F>
std::string thrown(rt::Runtime& rt, F&& f) {
  try {
    f();
  } catch (const rt::JavaThrow& t) {
    return rt.class_of(t.exception)->java_name();
  }
  return "";
}

const char* kPath = "Landroid/graphics/Path;";

struct Contents {
  std::vector<uint8_t> verbs;
  std::vector<float> coords, weights;
};

Contents contents(rt::Runtime& rt, int64_t path) {
  Contents c;
  bridge::path_contents(rt, path, c.verbs, c.coords, c.weights);
  return c;
}

enum : uint8_t { kMove, kLine, kQuad, kConic, kCubic, kClose };

const char* kPathParser = "Landroid/util/PathParser;";

// "java.lang.X: message" of the exception thrown by f, or "".
template <typename F>
std::string thrown_text(rt::Runtime& rt, F&& f) {
  try {
    f();
  } catch (const rt::JavaThrow& t) {
    std::string d = rt.describe_throwable(t.exception);
    return d.substr(0, d.find('\n'));
  }
  return "";
}

float float_field(rt::Runtime& rt, rt::Handle h, const char* name) {
  rt::Object& o = rt.nonnull(h, "o");
  rt::Field* f = o.klass->declared_field(name, "F");
  float v;
  uint32_t bits = o.fields.at(f->slot);
  std::memcpy(&v, &bits, 4);
  return v;
}

int64_t get_native_ptr(rt::Runtime& rt, rt::Handle h, const char* cls = "Landroid/graphics/Bitmap;") {
  rt::Object& o = rt.nonnull(h, cls);
  rt::Field* f = o.klass->declared_field("mNativePtr", "J");
  uint64_t low = o.fields.at(f->slot);
  uint64_t high = o.fields.at(f->slot + 1);
  return int64_t(low | (high << 32));
}

int32_t get_field_i32(rt::Runtime& rt, rt::Handle h, const char* name) {
  rt::Object& o = rt.nonnull(h, "o");
  rt::Field* f = o.klass->declared_field(name, "I");
  return int32_t(o.fields.at(f->slot));
}

int64_t get_field_i64(rt::Runtime& rt, rt::Handle h, const char* name) {
  rt::Object& o = rt.nonnull(h, "o");
  rt::Field* f = o.klass->declared_field(name, "J");
  uint64_t low = o.fields.at(f->slot);
  uint64_t high = o.fields.at(f->slot + 1);
  return int64_t(low | (high << 32));
}

void set_field_i64(rt::Runtime& rt, rt::Handle h, const char* name, int64_t val) {
  rt::Object& o = rt.nonnull(h, "o");
  rt::Field* f = o.klass->declared_field(name, "J");
  o.fields.at(f->slot) = uint32_t(uint64_t(val));
  o.fields.at(f->slot + 1) = uint32_t(uint64_t(val) >> 32);
}

std::vector<uint8_t> make_dummy_9patch_chunk() {
  std::vector<uint8_t> chunk(64, 0);
  chunk[0] = 0;
  chunk[1] = 2;
  chunk[2] = 2;
  chunk[3] = 4;
  int32_t pad = 4;
  std::memcpy(&chunk[12], &pad, 4);
  std::memcpy(&chunk[16], &pad, 4);
  std::memcpy(&chunk[20], &pad, 4);
  std::memcpy(&chunk[24], &pad, 4);
  int32_t x0 = 2, x1 = 8;
  std::memcpy(&chunk[32], &x0, 4);
  std::memcpy(&chunk[36], &x1, 4);
  int32_t y0 = 2, y1 = 8;
  std::memcpy(&chunk[40], &y0, 4);
  std::memcpy(&chunk[44], &y1, 4);
  uint32_t c = 1;
  for (int i = 0; i < 4; ++i) std::memcpy(&chunk[48 + i * 4], &c, 4);
  return chunk;
}

std::vector<uint8_t> make_png_rgba(int width, int height, uint32_t argb_color,
                                   const std::vector<uint8_t>& nptc = {}) {
  std::vector<uint8_t> png;
  const uint8_t sig[] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  png.insert(png.end(), sig, sig + sizeof(sig));

  auto write_chunk = [&](const char type[4], const uint8_t* data, size_t len) {
    uint8_t len_bytes[4] = {uint8_t(len >> 24), uint8_t(len >> 16), uint8_t(len >> 8), uint8_t(len)};
    png.insert(png.end(), len_bytes, len_bytes + 4);
    size_t type_start = png.size();
    png.insert(png.end(), type, type + 4);
    if (len > 0) png.insert(png.end(), data, data + len);
    uint32_t crc = uint32_t(mz_crc32(0, png.data() + type_start, len + 4));
    uint8_t crc_bytes[4] = {uint8_t(crc >> 24), uint8_t(crc >> 16), uint8_t(crc >> 8), uint8_t(crc)};
    png.insert(png.end(), crc_bytes, crc_bytes + 4);
  };

  uint8_t ihdr[13] = {uint8_t(width >> 24), uint8_t(width >> 16), uint8_t(width >> 8), uint8_t(width),
                      uint8_t(height >> 24), uint8_t(height >> 16), uint8_t(height >> 8), uint8_t(height),
                      8, 6, 0, 0, 0};
  write_chunk("IHDR", ihdr, 13);

  if (!nptc.empty()) {
    write_chunk("npTc", nptc.data(), nptc.size());
  }

  std::vector<uint8_t> raw;
  uint8_t a = uint8_t((argb_color >> 24) & 0xff);
  uint8_t r = uint8_t((argb_color >> 16) & 0xff);
  uint8_t g = uint8_t((argb_color >> 8) & 0xff);
  uint8_t b = uint8_t(argb_color & 0xff);
  for (int y = 0; y < height; ++y) {
    raw.push_back(0);  // None filter
    for (int x = 0; x < width; ++x) {
      raw.push_back(r);
      raw.push_back(g);
      raw.push_back(b);
      raw.push_back(a);
    }
  }

  mz_ulong comp_len = mz_compressBound(mz_ulong(raw.size()));
  std::vector<uint8_t> comp(comp_len);
  mz_compress(comp.data(), &comp_len, raw.data(), mz_ulong(raw.size()));
  write_chunk("IDAT", comp.data(), comp_len);
  write_chunk("IEND", nullptr, 0);

  return png;
}

}  // namespace

TEST(graphics_path_contours_follow_skpath) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;
  int64_t p = int64_t(call(rt, kPath, "nInit", "()J"));
  CHECK_EQ(call(rt, kPath, "nIsEmpty", "(J)Z", Args().j(p)), uint64_t(1));
  CHECK_EQ(call(rt, kPath, "nGetGenerationID", "(J)I", Args().j(p)), uint64_t(1));  // empty paths share id 1
  // A lineTo without moveTo starts at (0, 0).
  call(rt, kPath, "nLineTo", "(JFF)V", Args().j(p).f(10).f(0));
  call(rt, kPath, "nRLineTo", "(JFF)V", Args().j(p).f(0).f(5));
  call(rt, kPath, "nClose", "(J)V", Args().j(p));
  call(rt, kPath, "nClose", "(J)V", Args().j(p));  // a second close adds nothing
  // After a close, the next verb starts from the contour's start point.
  call(rt, kPath, "nRLineTo", "(JFF)V", Args().j(p).f(1).f(1));
  Contents c = contents(rt, p);
  CHECK(c.verbs == (std::vector<uint8_t>{kMove, kLine, kLine, kClose, kMove, kLine}));
  CHECK(c.coords == (std::vector<float>{0, 0, 10, 0, 10, 5, 0, 0, 1, 1}));
  CHECK(call(rt, kPath, "nGetGenerationID", "(J)I", Args().j(p)) > 1);

  // Conics: weight 1 is a quad, a non-positive weight a line.
  int64_t q = int64_t(call(rt, kPath, "nInit", "()J"));
  call(rt, kPath, "nConicTo", "(JFFFFF)V", Args().j(q).f(1).f(1).f(2).f(0).f(1));
  call(rt, kPath, "nConicTo", "(JFFFFF)V", Args().j(q).f(3).f(1).f(4).f(0).f(0));
  call(rt, kPath, "nConicTo", "(JFFFFF)V", Args().j(q).f(5).f(1).f(6).f(0).f(0.5f));
  c = contents(rt, q);
  CHECK(c.verbs == (std::vector<uint8_t>{kMove, kQuad, kLine, kConic}));
  CHECK(c.weights == std::vector<float>{0.5f});

  // Bounds include the control points.
  rt::GlobalRef rect(rt, rt.alloc(rt.find_class("Landroid/graphics/RectF;")));
  call(rt, kPath, "nComputeBounds", "(JLandroid/graphics/RectF;)V", Args().j(q).h(rect.get()));
  CHECK_EQ(float_field(rt, rect.get(), "left"), 0.0f);
  CHECK_EQ(float_field(rt, rect.get(), "top"), 0.0f);
  CHECK_EQ(float_field(rt, rect.get(), "right"), 6.0f);
  CHECK_EQ(float_field(rt, rect.get(), "bottom"), 1.0f);

  // A copy shares the generation until edited; reset forgets the fill type.
  uint64_t gen = call(rt, kPath, "nGetGenerationID", "(J)I", Args().j(q));
  int64_t copy = int64_t(call(rt, kPath, "nInit", "(J)J", Args().j(q)));
  CHECK_EQ(call(rt, kPath, "nGetGenerationID", "(J)I", Args().j(copy)), gen);
  call(rt, kPath, "nSetFillType", "(JI)V", Args().j(copy).i(1));
  call(rt, kPath, "nOffset", "(JFF)V", Args().j(copy).f(1).f(1));
  CHECK(call(rt, kPath, "nGetGenerationID", "(J)I", Args().j(copy)) != gen);
  CHECK_EQ(contents(rt, copy).coords[2], 2.0f);
  CHECK_EQ(contents(rt, q).coords[2], 1.0f);
  call(rt, kPath, "nReset", "(J)V", Args().j(copy));
  CHECK_EQ(call(rt, kPath, "nGetFillType", "(J)I", Args().j(copy)), uint64_t(0));
  CHECK_EQ(call(rt, kPath, "nIsEmpty", "(J)Z", Args().j(copy)), uint64_t(1));

  // Adding a path to itself doubles it.
  call(rt, kPath, "nAddPath", "(JJFF)V", Args().j(p).j(p).f(100).f(0));
  c = contents(rt, p);
  CHECK_EQ(c.verbs.size(), size_t(12));
  CHECK_EQ(c.coords[10], 100.0f);
  CHECK_EQ(thrown(rt, [&] { call(rt, kPath, "nIsEmpty", "(J)Z", Args().j(0x1234)); }),
           std::string("java.lang.IllegalStateException"));
}

// Arcs, transforms, boolean operations, convexity, rectangles and interpolation: Skia's own
// (SkPathBuilder, SkPath, PathOps), as HWUI's PathWrapper calls them.
TEST(graphics_path_skia_operations) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;
  auto make = [&] { return int64_t(call(rt, kPath, "nInit", "()J")); };
  auto rect = [&](int64_t p, float l, float t, float r, float b) {
    call(rt, kPath, "nAddRect", "(JFFFFI)V", Args().j(p).f(l).f(t).f(r).f(b).i(0));
  };
  const float w = 0.70710677f;  // SK_ScalarRoot2Over2: a quarter circle's conic weight

  // arcTo on an empty path moves to the arc's start: a quarter circle is one conic.
  int64_t arc = make();
  call(rt, kPath, "nArcTo", "(JFFFFFFZ)V", Args().j(arc).f(0).f(0).f(100).f(100).f(0).f(90).z(false));
  Contents c = contents(rt, arc);
  CHECK(c.verbs == (std::vector<uint8_t>{kMove, kConic}));
  CHECK(c.coords == (std::vector<float>{100, 50, 100, 100, 50, 100}));
  CHECK(c.weights == std::vector<float>{w});
  // A second arcTo of the same oval goes on without a line (its start is the last point).
  call(rt, kPath, "nArcTo", "(JFFFFFFZ)V", Args().j(arc).f(0).f(0).f(100).f(100).f(90).f(90).z(false));
  CHECK(contents(rt, arc).verbs == (std::vector<uint8_t>{kMove, kConic, kConic}));
  // addArc starts a contour of its own.
  int64_t added = make();
  call(rt, kPath, "nLineTo", "(JFF)V", Args().j(added).f(5).f(5));
  call(rt, kPath, "nAddArc", "(JFFFFFF)V", Args().j(added).f(0).f(0).f(100).f(100).f(180).f(90));
  c = contents(rt, added);
  CHECK(c.verbs == (std::vector<uint8_t>{kMove, kLine, kMove, kConic}));
  CHECK(c.coords == (std::vector<float>{0, 0, 5, 5, 0, 50, 0, 0, 50, 0}));

  // transform in place and into another path.
  const char* mx = "Landroid/graphics/Matrix;";
  int64_t m = int64_t(call(rt, "Landroid/graphics/Matrix$ExtraNatives;", "nCreate", "(J)J", Args().j(0)));
  call(rt, mx, "nSetTranslate", "(JFF)V", Args().j(m).f(5).f(7));
  int64_t square = make();
  rect(square, 0, 0, 10, 10);
  int64_t moved = make();
  call(rt, kPath, "nTransform", "(JJJ)V", Args().j(square).j(m).j(moved));
  CHECK(contents(rt, moved).coords == (std::vector<float>{5, 7, 15, 7, 15, 17, 5, 17}));
  CHECK_EQ(contents(rt, square).coords[0], 0.0f);
  call(rt, kPath, "nTransform", "(JJ)V", Args().j(square).j(m));
  CHECK_EQ(contents(rt, square).coords[0], 5.0f);

  // isRect, with the rectangle; isConvex.
  rt::GlobalRef bounds(rt, rt.alloc(rt.find_class("Landroid/graphics/RectF;")));
  CHECK_EQ(call(rt, kPath, "nIsRect", "(JLandroid/graphics/RectF;)Z", Args().j(square).h(bounds.get())), uint64_t(1));
  CHECK_EQ(float_field(rt, bounds.get(), "left"), 5.0f);
  CHECK_EQ(float_field(rt, bounds.get(), "bottom"), 17.0f);
  CHECK_EQ(call(rt, kPath, "nIsRect", "(JLandroid/graphics/RectF;)Z", Args().j(arc).h(rt::kNull)), uint64_t(0));
  CHECK_EQ(call(rt, kPath, "nIsConvex", "(J)Z", Args().j(square)), uint64_t(1));
  int64_t ell = make();
  call(rt, kPath, "nMoveTo", "(JFF)V", Args().j(ell).f(0).f(0));
  call(rt, kPath, "nLineTo", "(JFF)V", Args().j(ell).f(10).f(0));
  call(rt, kPath, "nLineTo", "(JFF)V", Args().j(ell).f(10).f(5));
  call(rt, kPath, "nLineTo", "(JFF)V", Args().j(ell).f(5).f(5));
  call(rt, kPath, "nLineTo", "(JFF)V", Args().j(ell).f(5).f(10));
  call(rt, kPath, "nLineTo", "(JFF)V", Args().j(ell).f(0).f(10));
  call(rt, kPath, "nClose", "(J)V", Args().j(ell));
  CHECK_EQ(call(rt, kPath, "nIsConvex", "(J)Z", Args().j(ell)), uint64_t(0));

  // Op (Path.Op: DIFFERENCE 0, INTERSECT 1, UNION 2): two overlapping squares.
  int64_t a = make(), b = make(), out = make();
  rect(a, 0, 0, 10, 10);
  rect(b, 5, 0, 15, 10);
  CHECK_EQ(call(rt, kPath, "nOp", "(JJIJ)Z", Args().j(a).j(b).i(2).j(out)), uint64_t(1));
  call(rt, kPath, "nComputeBounds", "(JLandroid/graphics/RectF;)V", Args().j(out).h(bounds.get()));
  CHECK_EQ(float_field(rt, bounds.get(), "left"), 0.0f);
  CHECK_EQ(float_field(rt, bounds.get(), "right"), 15.0f);
  CHECK_EQ(call(rt, kPath, "nOp", "(JJIJ)Z", Args().j(a).j(b).i(1).j(out)), uint64_t(1));
  CHECK_EQ(call(rt, kPath, "nIsRect", "(JLandroid/graphics/RectF;)Z", Args().j(out).h(bounds.get())), uint64_t(1));
  CHECK_EQ(float_field(rt, bounds.get(), "left"), 5.0f);
  CHECK_EQ(float_field(rt, bounds.get(), "right"), 10.0f);
  CHECK_EQ(call(rt, kPath, "nOp", "(JJIJ)Z", Args().j(a).j(b).i(9).j(out)), uint64_t(0));  // not an op

  // interpolate: SkPath::interpolate (weight 1 is the start path, 0 the end one).
  int64_t big = make(), mid = make();
  rect(big, 0, 0, 20, 20);
  CHECK_EQ(call(rt, kPath, "nIsInterpolatable", "(JJ)Z", Args().j(a).j(big)), uint64_t(1));
  CHECK_EQ(call(rt, kPath, "nIsInterpolatable", "(JJ)Z", Args().j(a).j(arc)), uint64_t(0));
  CHECK_EQ(call(rt, kPath, "nInterpolate", "(JJFJ)Z", Args().j(a).j(big).f(0.25f).j(mid)), uint64_t(1));
  CHECK(contents(rt, mid).coords == (std::vector<float>{0, 0, 17.5f, 0, 17.5f, 17.5f, 0, 17.5f}));
  CHECK_EQ(call(rt, kPath, "nInterpolate", "(JJFJ)Z", Args().j(a).j(arc).f(0.5f).j(mid)), uint64_t(0));
}

TEST(graphics_path_shapes_follow_skpath) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;
  int64_t p = int64_t(call(rt, kPath, "nInit", "()J"));
  // Rectangles start at the top left corner, clockwise (0) or not (1).
  call(rt, kPath, "nAddRect", "(JFFFFI)V", Args().j(p).f(0).f(0).f(4).f(2).i(0));
  call(rt, kPath, "nAddRect", "(JFFFFI)V", Args().j(p).f(0).f(0).f(4).f(2).i(1));
  Contents c = contents(rt, p);
  CHECK(c.verbs == (std::vector<uint8_t>{kMove, kLine, kLine, kLine, kClose, kMove, kLine, kLine, kLine, kClose}));
  CHECK(c.coords == (std::vector<float>{0, 0, 4, 0, 4, 2, 0, 2, 0, 0, 0, 2, 4, 2, 4, 0}));

  // Ovals: four conics from the middle of the right side.
  int64_t o = int64_t(call(rt, kPath, "nInit", "()J"));
  call(rt, kPath, "nAddOval", "(JFFFFI)V", Args().j(o).f(0).f(0).f(4).f(2).i(0));
  c = contents(rt, o);
  CHECK(c.verbs == (std::vector<uint8_t>{kMove, kConic, kConic, kConic, kConic, kClose}));
  CHECK(c.coords ==
        (std::vector<float>{4, 1, 4, 2, 2, 2, 0, 2, 0, 1, 0, 0, 2, 0, 4, 0, 4, 1}));
  CHECK_EQ(c.weights.size(), size_t(4));
  CHECK(std::fabs(c.weights[0] - 0.70710678f) < 1e-6f);
  // A circle of non-positive radius adds nothing.
  call(rt, kPath, "nAddCircle", "(JFFFI)V", Args().j(o).f(1).f(1).f(0).i(0));
  CHECK_EQ(contents(rt, o).verbs.size(), size_t(6));

  // Rounded rectangles: radii larger than the sides make an oval; small ones
  // a line then a conic per corner, from the left side.
  int64_t rr = int64_t(call(rt, kPath, "nInit", "()J"));
  call(rt, kPath, "nAddRoundRect", "(JFFFFFFI)V", Args().j(rr).f(0).f(0).f(4).f(4).f(5).f(5).i(0));
  CHECK_EQ(contents(rt, rr).verbs.size(), size_t(6));
  call(rt, kPath, "nReset", "(J)V", Args().j(rr));
  call(rt, kPath, "nAddRoundRect", "(JFFFFFFI)V", Args().j(rr).f(0).f(0).f(10).f(10).f(1).f(2).i(0));
  c = contents(rt, rr);
  CHECK(c.verbs == (std::vector<uint8_t>{kMove, kLine, kConic, kLine, kConic, kLine, kConic, kLine, kConic, kClose}));
  CHECK_EQ(c.coords[0], 0.0f);  // (left, bottom - ry)
  CHECK_EQ(c.coords[1], 8.0f);
  CHECK_EQ(c.coords[2], 0.0f);  // up the left side to (left, top + ry)
  CHECK_EQ(c.coords[3], 2.0f);
  CHECK_EQ(c.coords[4], 0.0f);  // control point: the top left corner
  CHECK_EQ(c.coords[5], 0.0f);
  CHECK_EQ(c.coords[6], 1.0f);  // (left + rx, top)
  CHECK_EQ(c.coords[7], 0.0f);
  // Negative radii: nothing; zero radii: a rectangle.
  call(rt, kPath, "nReset", "(J)V", Args().j(rr));
  call(rt, kPath, "nAddRoundRect", "(JFFFFFFI)V", Args().j(rr).f(0).f(0).f(10).f(10).f(-1).f(2).i(0));
  CHECK_EQ(call(rt, kPath, "nIsEmpty", "(J)Z", Args().j(rr)), uint64_t(1));
  // Per-corner radii are scaled down together when they overlap (CSS rule):
  // 8 + 8 on a side of 10 scales all radii by 10/16.
  rt::GlobalRef radii(rt, rt.new_array("[F", 8));
  float values[8] = {8, 8, 8, 8, 8, 8, 0, 0};
  std::memcpy(rt.array(radii.get(), "f").data.data(), values, sizeof values);
  call(rt, kPath, "nAddRoundRect", "(JFFFF[FI)V", Args().j(rr).f(0).f(0).f(10).f(10).h(radii.get()).i(0));
  c = contents(rt, rr);
  CHECK(c.verbs.size() == 10);
  CHECK_EQ(c.coords[6], 5.0f);  // left + 8 * 10/16
  rt::GlobalRef short_radii(rt, rt.new_array("[F", 7));
  CHECK_EQ(thrown(rt, [&] {
             call(rt, kPath, "nAddRoundRect", "(JFFFF[FI)V", Args().j(rr).f(0).f(0).f(1).f(1).h(short_radii.get()).i(0));
           }),
           std::string("java.lang.ArrayIndexOutOfBoundsException"));
}

// Path.approximate: [fraction, x, y] triplets, as HWUI computes them.
// android.util.PathParser: VectorDrawable's SVG path strings, parsed as HWUI
// does (numbers split at '-' and at a second '.', exponents kept), turned
// into SkPath verbs (smooth curves reflect the previous control point, 'z'
// moves the pen back, arcs become conics as in SkPath::arcTo), and morphed.
TEST(graphics_path_parser_follows_hwui) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;
  auto parse = [&](const std::string& s) {
    int64_t p = int64_t(call(rt, kPath, "nInit", "()J"));
    rt::GlobalRef str(rt, rt.new_string_utf8(s));
    call(rt, kPathParser, "nParseStringForPath", "(JLjava/lang/String;I)V",
         Args().j(p).h(str.get()).i(int32_t(s.size())));
    return p;
  };
  auto data = [&](const std::string& s) {
    rt::GlobalRef str(rt, rt.new_string_utf8(s));
    return int64_t(call(rt, kPathParser, "nCreatePathDataFromString", "(Ljava/lang/String;I)J",
                        Args().h(str.get()).i(int32_t(s.size()))));
  };

  Contents c = contents(rt, parse("M10,20 L30,40 z m5-5 10,0 h-3 v2 Z"));
  // The move to the contour's start after 'z' is replaced by the 'm' that follows, as
  // SkPathBuilder::moveTo does in Android 17's Skia (no two consecutive moves).
  CHECK(c.verbs == (std::vector<uint8_t>{kMove, kLine, kClose, kMove, kLine, kLine, kLine, kClose, kMove}));
  CHECK(c.coords == (std::vector<float>{10, 20, 30, 40, 15, 15, 25, 15, 22, 15, 22, 17, 15, 15}));

  c = contents(rt, parse("M0,0 C10,0 20,10 20,20 S30,40 40,40"));
  CHECK(c.verbs == (std::vector<uint8_t>{kMove, kCubic, kCubic}));
  CHECK(c.coords == (std::vector<float>{0, 0, 10, 0, 20, 10, 20, 20, 20, 30, 30, 40, 40, 40}));
  c = contents(rt, parse("M0,0 Q10,0 10,10 T10,30 M1e-1-2 L.5.5"));
  CHECK(c.verbs == (std::vector<uint8_t>{kMove, kQuad, kQuad, kMove, kLine}));
  CHECK(c.coords == (std::vector<float>{0, 0, 10, 0, 10, 10, 10, 20, 10, 30, 0.1f, -2, 0.5f, 0.5f}));

  // The upper half circle: two quarter conics, on integers like the input.
  c = contents(rt, parse("M0,0 A10,10 0 0,1 20,0"));
  CHECK(c.verbs == (std::vector<uint8_t>{kMove, kConic, kConic}));
  CHECK(c.coords == (std::vector<float>{0, 0, 0, -10, 10, -10, 20, -10, 20, 0}));
  CHECK_EQ(c.weights.size(), size_t(2));
  CHECK(std::fabs(c.weights[0] - 0.70710678f) < 1e-6f);
  // A null radius is a line; sweep 0 goes the other way round.
  c = contents(rt, parse("M0,0 a0,5 0 0 0 5,5 A10,10 0 0,0 25,5"));
  CHECK(c.verbs == (std::vector<uint8_t>{kMove, kLine, kConic, kConic}));
  CHECK(c.coords == (std::vector<float>{0, 0, 5, 5, 5, 15, 15, 15, 25, 15, 25, 5}));

  // HWUI's messages, word for word.
  const std::string iae = "java.lang.IllegalArgumentException: ";
  CHECK_EQ(thrown_text(rt, [&] { parse("M10"); }),
           iae + "M needs to be followed by a multiple of 2 floats. However, 1 float(s) are found. "
                 "Failure occurred at position 0 of path: M10");
  CHECK_EQ(thrown_text(rt, [&] { parse("M1e1-2.5.5"); }),
           iae + "M needs to be followed by a multiple of 2 floats. However, 3 float(s) are found. "
                 "Failure occurred at position 0 of path: M1e1-2.5.5");
  CHECK_EQ(thrown_text(rt, [&] { parse("M1,2 L3,4.5.6"); }),
           iae + "L needs to be followed by a multiple of 2 floats. However, 3 float(s) are found. "
                 "Failure occurred at position 5 of path: M1,2 L3,4.5.6");
  CHECK_EQ(thrown_text(rt, [&] { parse("X1"); }),
           iae + "X is not a valid verb. Failure occurred at position 0 of path: X1");
  CHECK_EQ(thrown_text(rt, [&] { parse("   "); }), iae + "Path string cannot be empty.");

  // Morphing: same verbs and float counts, floats interpolated.
  int64_t a = data("M0,0 L10,0"), b = data("M0,0 L20,10"), cubic = data("M0,0 C1,1 2,2 3,3");
  CHECK_EQ(call(rt, kPathParser, "nCanMorph", "(JJ)Z", Args().j(a).j(b)), uint64_t(1));
  CHECK_EQ(call(rt, kPathParser, "nCanMorph", "(JJ)Z", Args().j(a).j(cubic)), uint64_t(0));
  int64_t out = int64_t(call(rt, kPathParser, "nCreateEmptyPathData", "()J"));
  CHECK_EQ(call(rt, kPathParser, "nInterpolatePathData", "(JJJF)Z", Args().j(out).j(a).j(b).f(0.5f)), uint64_t(1));
  CHECK_EQ(call(rt, kPathParser, "nInterpolatePathData", "(JJJF)Z", Args().j(out).j(a).j(cubic).f(0.5f)),
           uint64_t(0));
  int64_t p = int64_t(call(rt, kPath, "nInit", "()J"));
  call(rt, kPathParser, "nCreatePathFromPathData", "(JJ)V", Args().j(p).j(out));
  c = contents(rt, p);
  CHECK(c.verbs == (std::vector<uint8_t>{kMove, kLine}));
  CHECK(c.coords == (std::vector<float>{0, 0, 15, 5}));
  int64_t copy = int64_t(call(rt, kPathParser, "nCreatePathData", "(J)J", Args().j(cubic)));
  call(rt, kPathParser, "nSetPathData", "(JJ)V", Args().j(out).j(copy));
  call(rt, kPathParser, "nCreatePathFromPathData", "(JJ)V", Args().j(p).j(out));
  CHECK(contents(rt, p).verbs == (std::vector<uint8_t>{kMove, kCubic}));
  CHECK_EQ(thrown_text(rt, [&] { data("Q1"); }),
           iae + "Q needs to be followed by a multiple of 4 floats. However, 1 float(s) are found. "
                 "Failure occurred at position 0 of path: Q1");
  call(rt, kPathParser, "nFinalize", "(J)V", Args().j(copy));
  CHECK_EQ(thrown(rt, [&] { call(rt, kPathParser, "nCreatePathData", "(J)J", Args().j(copy)); }),
           std::string("java.lang.IllegalStateException"));
}

TEST(graphics_path_approximate) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;
  auto approximate = [&](int64_t p, float error) {
    rt::Handle a = rt::Handle(call(rt, kPath, "nApproximate", "(JF)[F", Args().j(p).f(error)));
    rt::ArrayObject& arr = rt.array(a, "f");
    std::vector<float> v(arr.length);
    std::memcpy(v.data(), arr.data.data(), arr.length * 4);
    return v;
  };
  // A lone moveTo: two copies of its point.
  int64_t p = int64_t(call(rt, kPath, "nInit", "()J"));
  call(rt, kPath, "nMoveTo", "(JFF)V", Args().j(p).f(5).f(5));
  CHECK(approximate(p, 0.5f) == (std::vector<float>{0, 5, 5, 1, 5, 5}));
  // Lines: fractions of the total length; a close goes back to the start.
  call(rt, kPath, "nLineTo", "(JFF)V", Args().j(p).f(8).f(9));
  call(rt, kPath, "nClose", "(J)V", Args().j(p));
  CHECK(approximate(p, 0.5f) == (std::vector<float>{0, 5, 5, 0.5f, 8, 9, 1, 5, 5}));
  // The cubic of PathInterpolator(0.4, 0, 0.2, 1): ends exact, increasing
  // fractions, every chord within the error of the curve's middle.
  int64_t c = int64_t(call(rt, kPath, "nInit", "()J"));
  call(rt, kPath, "nMoveTo", "(JFF)V", Args().j(c).f(0).f(0));
  call(rt, kPath, "nCubicTo", "(JFFFFFF)V", Args().j(c).f(0.4f).f(0).f(0.2f).f(1).f(1).f(1));
  std::vector<float> v = approximate(c, 0.002f);
  CHECK(v.size() % 3 == 0 && v.size() > 30);
  CHECK_EQ(v[0], 0.0f);
  CHECK_EQ(v[v.size() - 3], 1.0f);
  CHECK_EQ(v[v.size() - 2], 1.0f);
  CHECK_EQ(v[v.size() - 1], 1.0f);
  for (size_t i = 3; i < v.size(); i += 3) CHECK(v[i] > v[i - 3]);
  // An oval (conics) is approximated too, ending where it started.
  int64_t o = int64_t(call(rt, kPath, "nInit", "()J"));
  call(rt, kPath, "nAddOval", "(JFFFFI)V", Args().j(o).f(0).f(0).f(2).f(2).i(0));
  v = approximate(o, 0.01f);
  CHECK(v.size() > 12);
  CHECK_EQ(v[1], 2.0f);
  CHECK_EQ(v[v.size() - 2], 2.0f);
  CHECK(std::fabs(v[v.size() - 1] - 1.0f) < 1e-6f);
}

TEST(graphics_paint_properties) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;
  const char* paint = "Landroid/graphics/Paint;";
  int64_t p = int64_t(call(rt, paint, "nInit", "()J"));
  // SkFont's and SkPaint's defaults.
  float size;
  uint32_t bits = uint32_t(call(rt, paint, "nGetTextSize", "(J)F", Args().j(p)));
  std::memcpy(&size, &bits, 4);
  CHECK_EQ(size, 12.0f);
  CHECK_EQ(call(rt, paint, "nGetStrokeMiter", "(J)F", Args().j(p)), uint64_t(0x40800000));  // 4.0f
  call(rt, paint, "nSetAntiAlias", "(JZ)V", Args().j(p).i(1));
  call(rt, paint, "nSetFakeBoldText", "(JZ)V", Args().j(p).i(1));
  call(rt, paint, "nSetAntiAlias", "(JZ)V", Args().j(p).i(0));
  CHECK_EQ(call(rt, paint, "nGetFlags", "(J)I", Args().j(p)), uint64_t(0x20));
  // Locale lists: the empty list is 0, the same tags the same id.
  int32_t en = int32_t(call(rt, paint, "nSetTextLocales", "(JLjava/lang/String;)I", Args().j(p).h(rt.new_string_utf8("en-US"))));
  CHECK(en > 0);
  CHECK_EQ(int32_t(call(rt, paint, "nSetTextLocales", "(JLjava/lang/String;)I", Args().j(p).h(rt.new_string_utf8("en-US")))), en);
  CHECK_EQ(int32_t(call(rt, paint, "nSetTextLocales", "(JLjava/lang/String;)I", Args().j(p).h(rt.new_string_utf8("")))), 0);
  CHECK_EQ(thrown(rt, [&] { call(rt, paint, "nSetTextLocalesByMinikinLocaleListId", "(JI)V", Args().j(p).i(1 << 20)); }),
           std::string("java.lang.IllegalArgumentException"));
  // A copy measures text the same until a text property changes.
  int64_t q = int64_t(call(rt, paint, "nInitWithPaint", "(J)J", Args().j(p)));
  CHECK_EQ(call(rt, paint, "nEqualsForTextMeasurement", "(JJ)Z", Args().j(p).j(q)), uint64_t(1));
  call(rt, paint, "nSetColor", "(JI)V", Args().j(q).i(int32_t(0xFFFF0000)));
  CHECK_EQ(call(rt, paint, "nEqualsForTextMeasurement", "(JJ)Z", Args().j(p).j(q)), uint64_t(1));
  call(rt, paint, "nSetLetterSpacing", "(JF)V", Args().j(q).f(0.1f));
  CHECK_EQ(call(rt, paint, "nEqualsForTextMeasurement", "(JJ)Z", Args().j(p).j(q)), uint64_t(0));
  // HWUI keeps a shadow only for a positive radius.
  call(rt, paint, "nSetShadowLayer", "(JFFFJJ)V", Args().j(p).f(0).f(1).f(1).j(0).j(0));
  CHECK_EQ(call(rt, paint, "nHasShadowLayer", "(J)Z", Args().j(p)), uint64_t(0));
}

TEST(graphics_typeface_styles_follow_hwui) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;
  const char* tf = "Landroid/graphics/Typeface;";
  const char* fb = "Landroid/graphics/fonts/Font$Builder;";
  const char* ffb = "Landroid/graphics/fonts/FontFamily$Builder;";
  // No default typeface yet: a typeface relative to "null" cannot be made.
  CHECK_EQ(thrown(rt, [&] { call(rt, tf, "nativeCreateFromTypeface", "(JI)J", Args().j(0).i(1)); }),
           std::string("java.lang.IllegalStateException"));

  // A font over a direct buffer (its address and capacity).
  int64_t data = bridge::native_alloc(rt, 16);
  rt::GlobalRef buffer(rt, rt.alloc(rt.find_class("Ljava/nio/Buffer;")));
  rt::Object& b = rt.nonnull(buffer.get(), "b");
  rt::Field* address = b.klass->declared_field("address", "J");
  rt::Field* capacity = b.klass->declared_field("capacity", "I");
  b.fields.at(address->slot) = uint32_t(data);
  b.fields.at(address->slot + 1) = uint32_t(uint64_t(data) >> 32);
  b.fields.at(capacity->slot) = 16;
  auto font = [&](int32_t weight, bool italic) {
    int64_t builder = int64_t(call(rt, fb, "nInitBuilder", "()J"));
    call(rt, fb, "nAddAxis", "(JIF)V", Args().j(builder).i(0x77676874).f(float(weight)));  // 'wght'
    return int64_t(call(rt, fb, "nBuild", "(JLjava/nio/ByteBuffer;Ljava/lang/String;Ljava/lang/String;IZI)J",
                        Args().j(builder).h(buffer.get()).h(rt.new_string_utf8("/system/fonts/X.ttf"))
                            .h(rt.new_string_utf8("en")).i(weight).i(italic).i(0)));
  };
  const char* fo = "Landroid/graphics/fonts/Font;";
  int64_t bold = font(700, false), light_italic = font(300, true);
  CHECK_EQ(call(rt, fo, "nGetPackedStyle", "(J)I", Args().j(light_italic)), uint64_t(300 | 1 << 16));
  CHECK_EQ(call(rt, fo, "nGetAxisInfo", "(JI)J", Args().j(bold).i(0)), (uint64_t(0x77676874) << 32) | 0x442F0000);
  CHECK_EQ(call(rt, fo, "nGetBufferAddress", "(J)J", Args().j(bold)), uint64_t(data));
  // The builder is consumed by nBuild.
  int64_t used = int64_t(call(rt, fb, "nInitBuilder", "()J"));
  call(rt, fb, "nBuild", "(JLjava/nio/ByteBuffer;Ljava/lang/String;Ljava/lang/String;IZI)J",
       Args().j(used).h(buffer.get()).h(rt::kNull).h(rt::kNull).i(400).i(0).i(0));
  CHECK_EQ(thrown(rt, [&] { call(rt, fb, "nAddAxis", "(JIF)V", Args().j(used).i(1).f(1)); }),
           std::string("java.lang.IllegalStateException"));

  int64_t family_builder = int64_t(call(rt, ffb, "nInitBuilder", "()J"));
  CHECK_EQ(thrown(rt, [&] {
             call(rt, ffb, "nBuild", "(JLjava/lang/String;IZZI)J", Args().j(family_builder).h(rt::kNull).i(0).i(0).i(0).i(0));
           }),
           std::string("java.lang.IllegalArgumentException"));  // no font: no coverage
  family_builder = int64_t(call(rt, ffb, "nInitBuilder", "()J"));
  call(rt, ffb, "nAddFont", "(JJ)V", Args().j(family_builder).j(light_italic));
  call(rt, ffb, "nAddFont", "(JJ)V", Args().j(family_builder).j(bold));
  int64_t family = int64_t(call(rt, ffb, "nBuild", "(JLjava/lang/String;IZZI)J",
                                Args().j(family_builder).h(rt::kNull).i(0).i(0).i(0).i(0)));

  // Style resolved from the font closest to (400, upright): the light italic
  // one (1 + 2) and the bold one (3) tie, the first wins.
  rt::GlobalRef families(rt, rt.new_array("[J", 1));
  std::memcpy(rt.array(families.get(), "j").data.data(), &family, 8);
  int64_t base = int64_t(call(rt, tf, "nativeCreateFromArray", "([JJII)J", Args().h(families.get()).j(0).i(-1).i(-1)));
  CHECK_EQ(call(rt, tf, "nativeGetWeight", "(J)I", Args().j(base)), uint64_t(300));
  CHECK_EQ(call(rt, tf, "nativeGetStyle", "(J)I", Args().j(base)), uint64_t(2));  // ITALIC
  // Relative styles add 300 for BOLD to the base weight.
  int64_t bold_italic = int64_t(call(rt, tf, "nativeCreateFromTypeface", "(JI)J", Args().j(base).i(3)));
  CHECK_EQ(call(rt, tf, "nativeGetWeight", "(J)I", Args().j(bold_italic)), uint64_t(600));
  CHECK_EQ(call(rt, tf, "nativeGetStyle", "(J)I", Args().j(bold_italic)), uint64_t(3));
  int64_t exact = int64_t(call(rt, tf, "nativeCreateFromTypefaceWithExactStyle", "(JIZ)J", Args().j(base).i(650).i(0)));
  CHECK_EQ(call(rt, tf, "nativeGetStyle", "(J)I", Args().j(exact)), uint64_t(1));  // BOLD from 600
  int64_t alias = int64_t(call(rt, tf, "nativeCreateWeightAlias", "(JI)J", Args().j(base).i(900)));
  CHECK_EQ(call(rt, tf, "nativeGetWeight", "(J)I", Args().j(alias)), uint64_t(900));
  // Once a default exists, "null" means it.
  call(rt, tf, "nativeSetDefault", "(J)V", Args().j(exact));
  int64_t from_default = int64_t(call(rt, tf, "nativeCreateFromTypeface", "(JI)J", Args().j(0).i(0)));
  CHECK_EQ(call(rt, tf, "nativeGetWeight", "(J)I", Args().j(from_default)), uint64_t(300));

  // nativeForceSetStaticFinalField writes Typeface's static fields.
  rt::GlobalRef value(rt, rt.alloc(rt.find_class("Landroid/graphics/Typeface;")));
  call(rt, tf, "nativeForceSetStaticFinalField", "(Ljava/lang/String;Landroid/graphics/Typeface;)V",
       Args().h(rt.new_string_utf8("DEFAULT")).h(value.get()));
  rt::Class* c = rt.find_class("Landroid/graphics/Typeface;");
  CHECK_EQ(c->statics.at(c->declared_field("DEFAULT", "Landroid/graphics/Typeface;")->slot), value.get());
  CHECK_EQ(thrown(rt, [&] {
             call(rt, tf, "nativeForceSetStaticFinalField", "(Ljava/lang/String;Landroid/graphics/Typeface;)V",
                  Args().h(rt.new_string_utf8("ABSENT")).h(value.get()));
           }),
           std::string("java.lang.RuntimeException"));
  bridge::native_free(rt, data);
}

TEST(graphics_matrix_follows_skmatrix) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;
  const char* mx = "Landroid/graphics/Matrix;";
  const char* ex = "Landroid/graphics/Matrix$ExtraNatives;";
  auto create = [&] { return int64_t(call(rt, ex, "nCreate", "(J)J", Args().j(0))); };
  auto values = [&](int64_t m) {
    rt::GlobalRef arr(rt, rt.new_array("[F", 9));
    call(rt, mx, "nGetValues", "(J[F)V", Args().j(m).h(arr.get()));
    std::vector<float> v(9);
    std::memcpy(v.data(), rt.array(arr.get(), "f").data.data(), 36);
    return v;
  };
  auto map = [&](int64_t m, float x, float y, bool point) {
    rt::GlobalRef arr(rt, rt.new_array("[F", 2));
    float xy[2] = {x, y};
    std::memcpy(rt.array(arr.get(), "f").data.data(), xy, 8);
    call(rt, mx, "nMapPoints", "(J[FI[FIIZ)V", Args().j(m).h(arr.get()).i(0).h(arr.get()).i(0).i(1).i(point));
    std::memcpy(xy, rt.array(arr.get(), "f").data.data(), 8);
    return std::vector<float>{xy[0], xy[1]};
  };
  int64_t m = create();
  CHECK_EQ(call(rt, mx, "nIsIdentity", "(J)Z", Args().j(m)), uint64_t(1));
  // A quarter turn is exact (sine and cosine snapped to zero) and keeps
  // rectangles rectangles.
  call(rt, mx, "nSetRotate", "(JF)V", Args().j(m).f(90));
  CHECK(values(m) == (std::vector<float>{0, -1, 0, 1, 0, 0, 0, 0, 1}));
  CHECK(map(m, 1, 0, true) == (std::vector<float>{0, 1}));
  CHECK_EQ(call(rt, mx, "nRectStaysRect", "(J)Z", Args().j(m)), uint64_t(1));
  call(rt, mx, "nSetRotate", "(JF)V", Args().j(m).f(0));
  CHECK_EQ(call(rt, mx, "nIsIdentity", "(J)Z", Args().j(m)), uint64_t(1));
  // Composition order: pre applies first to the point, post last.
  call(rt, mx, "nSetScale", "(JFF)V", Args().j(m).f(2).f(3));
  call(rt, mx, "nPreTranslate", "(JFF)V", Args().j(m).f(1).f(1));
  call(rt, mx, "nPostTranslate", "(JFF)V", Args().j(m).f(10).f(0));
  CHECK(map(m, 0, 0, true) == (std::vector<float>{12, 3}));  // ((0,0)+(1,1))*(2,3)+(10,0)
  CHECK(map(m, 1, 1, false) == (std::vector<float>{2, 3}));  // vectors ignore the translation
  // Inversion: exact for scale and translate; a singular matrix leaves the
  // destination untouched.
  int64_t inv = create();
  CHECK_EQ(call(rt, mx, "nInvert", "(JJ)Z", Args().j(m).j(inv)), uint64_t(1));
  CHECK(map(inv, 12, 3, true) == (std::vector<float>{0, 0}));
  call(rt, mx, "nSetScale", "(JFF)V", Args().j(m).f(0).f(1));
  CHECK_EQ(call(rt, mx, "nInvert", "(JJ)Z", Args().j(m).j(inv)), uint64_t(0));
  CHECK(map(inv, 12, 3, true) == (std::vector<float>{0, 0}));
  // Rectangles: bounds of the mapped corners, false once rotated off-axis.
  rt::GlobalRef src(rt, rt.alloc(rt.find_class("Landroid/graphics/RectF;")));
  rt::GlobalRef dst(rt, rt.alloc(rt.find_class("Landroid/graphics/RectF;")));
  auto set_rect = [&](rt::Handle h, float l, float t, float r, float b) {
    rt::Object& o = rt.nonnull(h, "r");
    const char* names[4] = {"left", "top", "right", "bottom"};
    float v[4] = {l, t, r, b};
    for (int i = 0; i < 4; ++i) {
      uint32_t bits;
      std::memcpy(&bits, &v[i], 4);
      o.fields.at(o.klass->declared_field(names[i], "F")->slot) = bits;
    }
  };
  set_rect(src.get(), 0, 0, 2, 2);
  call(rt, mx, "nSetRotate", "(JFFF)V", Args().j(m).f(45).f(1).f(1));
  CHECK_EQ(call(rt, mx, "nMapRect", "(JLandroid/graphics/RectF;Landroid/graphics/RectF;)Z", Args().j(m).h(dst.get()).h(src.get())),
           uint64_t(0));
  CHECK(std::fabs(float_field(rt, dst.get(), "left") - (1 - std::sqrt(2.0f))) < 1e-5f);
  CHECK(std::fabs(float_field(rt, dst.get(), "bottom") - (1 + std::sqrt(2.0f))) < 1e-5f);
  // setRectToRect CENTER: uniform scale, centred on the long axis.
  set_rect(dst.get(), 0, 0, 10, 4);
  CHECK_EQ(call(rt, mx, "nSetRectToRect", "(JLandroid/graphics/RectF;Landroid/graphics/RectF;I)Z",
                Args().j(m).h(src.get()).h(dst.get()).i(2)),
           uint64_t(1));
  CHECK(values(m) == (std::vector<float>{2, 0, 3, 0, 2, 0, 0, 0, 1}));
  // An empty source: identity and false.
  set_rect(src.get(), 1, 1, 1, 5);
  CHECK_EQ(call(rt, mx, "nSetRectToRect", "(JLandroid/graphics/RectF;Landroid/graphics/RectF;I)Z",
                Args().j(m).h(src.get()).h(dst.get()).i(0)),
           uint64_t(0));
  CHECK_EQ(call(rt, mx, "nIsIdentity", "(J)Z", Args().j(m)), uint64_t(1));
  // A copy, then equality by value.
  call(rt, mx, "nSetSkew", "(JFF)V", Args().j(m).f(0.5f).f(0));
  int64_t copy = int64_t(call(rt, ex, "nCreate", "(J)J", Args().j(m)));
  CHECK_EQ(call(rt, mx, "nEquals", "(JJ)Z", Args().j(m).j(copy)), uint64_t(1));
  CHECK_EQ(call(rt, mx, "nEquals", "(JJ)Z", Args().j(m).j(inv)), uint64_t(0));
}

// Canvas without pixels (J4): HWUI's save stack with its partial saves, the
// current matrix, and the clip's device bounds as SkCanvas rounds them.
TEST(graphics_canvas_state_follows_skia) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;
  const char* cv = "Landroid/graphics/Canvas;";
  rt::GlobalRef rect(rt, rt.alloc(rt.find_class("Landroid/graphics/Rect;")));
  auto clip = [&](int64_t c) {
    uint64_t nonempty = call(rt, cv, "nGetClipBounds", "(JLandroid/graphics/Rect;)Z", Args().j(c).h(rect.get()));
    std::string out = nonempty ? "1:" : "0:";
    for (const char* f : {"left", "top", "right", "bottom"}) out += std::to_string(get_field_i32(rt, rect.get(), f)) + " ";
    return out;
  };
  auto i32 = [&](int64_t c, const char* name) { return int32_t(call(rt, cv, name, "(J)I", Args().j(c))); };
  auto reject = [&](int64_t c, float l, float t, float r, float b) {
    return call(rt, cv, "nQuickReject", "(JFFFF)Z", Args().j(c).f(l).f(t).f(r).f(b)) != 0;
  };
  auto clip_rect = [&](int64_t c, float l, float t, float r, float b, int32_t op) {
    return call(rt, cv, "nClipRect", "(JFFFFI)Z", Args().j(c).f(l).f(t).f(r).f(b).i(op)) != 0;
  };

  // new Canvas(): no target, so an empty clip.
  int64_t none = int64_t(call(rt, cv, "nInitRaster", "(J)J", Args().j(0)));
  CHECK_EQ(i32(none, "nGetWidth"), 0);
  CHECK_EQ(i32(none, "nGetSaveCount"), 1);
  CHECK_EQ(clip(none), std::string("0:0 0 0 0 "));
  CHECK(reject(none, 0, 0, 10, 10));
  CHECK_EQ(call(rt, cv, "nRestore", "(J)Z", Args().j(none)), uint64_t(0));  // Canvas.java: underflow

  rt::Handle bm = rt::Handle(call(rt, "Landroid/graphics/Bitmap;", "nativeCreate",
                                  "([IIIIIIZJ)Landroid/graphics/Bitmap;",
                                  Args().h(rt::kNull).i(0).i(100).i(100).i(50).i(5).z(true).j(0)));
  rt::GlobalRef keep(rt, bm);
  int64_t bitmap = get_native_ptr(rt, bm);
  int64_t c = int64_t(call(rt, cv, "nInitRaster", "(J)J", Args().j(bitmap)));
  CHECK_EQ(i32(c, "nGetWidth"), 100);
  CHECK_EQ(i32(c, "nGetHeight"), 50);
  CHECK_EQ(call(rt, cv, "nIsOpaque", "(J)Z", Args().j(c)), uint64_t(0));
  CHECK_EQ(clip(c), std::string("1:0 0 100 50 "));

  // Matrix and a clip rounded to device pixels (no antialiasing).
  CHECK_EQ(int32_t(call(rt, cv, "nSave", "(JI)I", Args().j(c).i(3))), 1);
  call(rt, cv, "nTranslate", "(JFF)V", Args().j(c).f(10).f(5));
  call(rt, cv, "nScale", "(JFF)V", Args().j(c).f(2).f(2));
  CHECK(clip_rect(c, 0, 0, 20.3f, 10, 1));  // device 10,5 to 50.6,25: 10 5 51 25
  CHECK_EQ(clip(c), std::string("1:0 0 21 10 "));  // 20.5 rounds up
  CHECK(reject(c, 30, 0, 40, 5));    // device x 70..90, beyond the clip outset by 1
  CHECK(!reject(c, 20, 0, 30, 5));   // device x 50..70 meets 9..52
  int64_t m = int64_t(call(rt, "Landroid/graphics/Matrix$ExtraNatives;", "nCreate", "(J)J", Args().j(0)));
  call(rt, cv, "nGetMatrix", "(JJ)V", Args().j(c).j(m));
  CHECK(bridge::skmatrix::of(rt, m) == (bridge::skmatrix::Values{2, 0, 10, 0, 2, 5, 0, 0, 1}));
  CHECK_EQ(call(rt, cv, "nRestore", "(J)Z", Args().j(c)), uint64_t(1));
  CHECK_EQ(i32(c, "nGetSaveCount"), 1);
  CHECK_EQ(clip(c), std::string("1:0 0 100 50 "));

  // Difference: a band along a whole edge shrinks the bounds, a hole does not.
  call(rt, cv, "nSave", "(JI)I", Args().j(c).i(3));
  CHECK(clip_rect(c, 0, 0, 100, 10, 0));
  CHECK(clip_rect(c, 40, 20, 60, 30, 0));
  CHECK_EQ(clip(c), std::string("1:0 10 100 50 "));
  call(rt, cv, "nRestoreToCount", "(JI)V", Args().j(c).i(1));

  // A save of the matrix only (HWUI's partial save): the clip outlives restore.
  CHECK_EQ(int32_t(call(rt, cv, "nSave", "(JI)I", Args().j(c).i(1))), 1);
  call(rt, cv, "nTranslate", "(JFF)V", Args().j(c).f(5).f(0));
  clip_rect(c, 0, 0, 10, 10, 1);
  call(rt, cv, "nRestore", "(J)Z", Args().j(c));
  CHECK_EQ(clip(c), std::string("1:5 0 15 10 "));  // identity matrix again

  // A new target resets everything; a quarter turn keeps rectangles exact.
  call(rt, cv, "nSetBitmap", "(JJ)V", Args().j(c).j(bitmap));
  call(rt, cv, "nTranslate", "(JFF)V", Args().j(c).f(50).f(0));
  call(rt, cv, "nRotate", "(JF)V", Args().j(c).f(90));
  CHECK(clip_rect(c, 0, 0, 10, 20, 1));  // device 30 0 50 10
  CHECK_EQ(clip(c), std::string("1:0 0 10 20 "));
  call(rt, cv, "nSetMatrix", "(JJ)V", Args().j(c).j(0));
  CHECK_EQ(clip(c), std::string("1:30 0 50 10 "));

  // Clip by a path: its bounds; an empty path rejects everything.
  call(rt, cv, "nSetBitmap", "(JJ)V", Args().j(c).j(bitmap));
  int64_t tri = int64_t(call(rt, kPath, "nInit", "()J"));
  call(rt, kPath, "nMoveTo", "(JFF)V", Args().j(tri).f(0.5f).f(0));
  call(rt, kPath, "nLineTo", "(JFF)V", Args().j(tri).f(30).f(0));
  call(rt, kPath, "nLineTo", "(JFF)V", Args().j(tri).f(0).f(39.5f));
  CHECK_EQ(call(rt, cv, "nClipPath", "(JJI)Z", Args().j(c).j(tri).i(1)), uint64_t(1));
  CHECK_EQ(clip(c), std::string("1:0 0 30 40 "));
  int64_t nothing = int64_t(call(rt, kPath, "nInit", "()J"));
  CHECK_EQ(call(rt, cv, "nQuickReject", "(JJ)Z", Args().j(c).j(nothing)), uint64_t(1));
  CHECK_EQ(call(rt, cv, "nQuickReject", "(JJ)Z", Args().j(c).j(tri)), uint64_t(0));
  CHECK_EQ(thrown(rt, [&] { call(rt, cv, "nGetSaveCount", "(J)I", Args().j(tri)); }),
           std::string("java.lang.IllegalStateException"));
}

// Drawing (J7): BaseCanvas natives into a Bitmap's pixels through Skia, with
// HWUI's persistent clips, paint effects and pixel conversions.
TEST(graphics_canvas_draws_into_bitmaps_with_skia) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;
  const char* cv = "Landroid/graphics/Canvas;";
  const char* bc = "Landroid/graphics/BaseCanvas;";
  const char* pt = "Landroid/graphics/Paint;";
  const char* bmc = "Landroid/graphics/Bitmap;";
  rt::Handle bm = rt::Handle(call(rt, bmc, "nativeCreate", "([IIIIIIZJ)Landroid/graphics/Bitmap;",
                                  Args().h(rt::kNull).i(0).i(20).i(20).i(10).i(5).z(true).j(0)));
  rt::GlobalRef keep(rt, bm);
  int64_t bitmap = get_native_ptr(rt, bm);
  auto pixel = [&](int32_t x, int32_t y) {
    return uint32_t(call(rt, bmc, "nativeGetPixel", "(JII)I", Args().j(bitmap).i(x).i(y)));
  };
  int64_t c = int64_t(call(rt, cv, "nInitRaster", "(J)J", Args().j(bitmap)));
  call(rt, bc, "nDrawColor", "(JII)V", Args().j(c).i(int32_t(0xFFFFFFFF)).i(3));
  CHECK_EQ(pixel(0, 0), 0xFFFFFFFFu);

  // A plain rectangle, edges on pixel boundaries (no antialiasing by default).
  int64_t paint = int64_t(call(rt, pt, "nInit", "()J"));
  call(rt, pt, "nSetColor", "(JI)V", Args().j(paint).i(int32_t(0xFFFF0000)));
  call(rt, bc, "nDrawRect", "(JFFFFJ)V", Args().j(c).f(2).f(2).f(6).f(6).j(paint));
  CHECK_EQ(pixel(3, 3), 0xFFFF0000u);
  CHECK_EQ(pixel(6, 3), 0xFFFFFFFFu);

  // A matrix-only save keeps its clip after restore (HWUI's partial saves).
  call(rt, cv, "nSave", "(JI)I", Args().j(c).i(1));
  call(rt, cv, "nClipRect", "(JFFFFI)Z", Args().j(c).f(10).f(0).f(20).f(10).i(1));
  call(rt, cv, "nRestore", "(J)Z", Args().j(c));
  call(rt, pt, "nSetColor", "(JI)V", Args().j(paint).i(int32_t(0xFF0000FF)));
  call(rt, bc, "nDrawRect", "(JFFFFJ)V", Args().j(c).f(0).f(8).f(20).f(10).j(paint));
  CHECK_EQ(pixel(15, 9), 0xFF0000FFu);
  CHECK_EQ(pixel(5, 9), 0xFFFFFFFFu);
  call(rt, cv, "nSetBitmap", "(JJ)V", Args().j(c).j(bitmap));  // a new target: no clip

  // A colour filter (BlendModeColorFilter, SRC_IN) replaces the colour.
  int64_t filter = int64_t(call(rt, "Landroid/graphics/BlendModeColorFilter;", "native_CreateBlendModeFilter", "(II)J",
                                Args().i(int32_t(0xFF00FF00)).i(5)));
  call(rt, pt, "nSetColorFilter", "(JJ)J", Args().j(paint).j(filter));
  call(rt, bc, "nDrawRect", "(JFFFFJ)V", Args().j(c).f(0).f(0).f(1).f(1).j(paint));
  CHECK_EQ(pixel(0, 0), 0xFF00FF00u);
  call(rt, pt, "nSetColorFilter", "(JJ)J", Args().j(paint).j(0));

  // A horizontal gradient from red to blue (Color longs, sRGB).
  rt::Handle colors = rt.new_array("[J", 2);
  int64_t longs[2] = {int64_t(uint64_t(0xFFFF0000u) << 32), int64_t(uint64_t(0xFF0000FFu) << 32)};
  std::memcpy(rt.array(colors, "long[]").data.data(), longs, sizeof longs);
  // An instance native in Android 17: the LinearGradient first (unused by the native).
  int64_t shader = int64_t(call(rt, "Landroid/graphics/LinearGradient;", "nativeCreate", "(JFFFF[J[FIJ)J",
                                Args().h(rt::kNull).j(0).f(0).f(0).f(20).f(0).h(colors).h(rt::kNull).i(0).j(0)));
  CHECK(shader != 0);
  call(rt, pt, "nSetShader", "(JJ)J", Args().j(paint).j(shader));
  call(rt, bc, "nDrawPaint", "(JJ)V", Args().j(c).j(paint));
  uint32_t left = pixel(0, 5), right = pixel(19, 5);
  CHECK((left >> 16 & 0xFF) > 0xE0 && (left & 0xFF) < 0x20);
  CHECK((right & 0xFF) > 0xE0 && (right >> 16 & 0xFF) < 0x20);

  // An antialiased circle: partly covered pixels at its edge.
  call(rt, pt, "nSetShader", "(JJ)J", Args().j(paint).j(0));
  call(rt, bc, "nDrawColor", "(JII)V", Args().j(c).i(int32_t(0xFFFFFFFF)).i(3));
  call(rt, pt, "nSetColor", "(JI)V", Args().j(paint).i(int32_t(0xFF000000)));
  call(rt, pt, "nSetAntiAlias", "(JZ)V", Args().j(paint).z(true));
  call(rt, bc, "nDrawCircle", "(JFFFJ)V", Args().j(c).f(10).f(5).f(4).j(paint));
  CHECK_EQ(pixel(10, 5), 0xFF000000u);
  uint32_t edge = pixel(6, 3) & 0xFF;  // the circle crosses this pixel
  CHECK(edge > 0x10 && edge < 0xF0);
  CHECK_EQ(pixel(5, 5), 0xFFFFFFFFu);
}

// Region: SkRegion's canonical bands, boolean operations, iteration order
// and toString, the instance natives reading Region.mNativeRegion.
TEST(graphics_region_follows_skregion) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;
  const char* rg = "Landroid/graphics/Region;";
  auto make = [&] { return int64_t(call(rt, rg, "nativeConstructor", "()J")); };
  auto set_rect = [&](int64_t r, int32_t l, int32_t t, int32_t rr, int32_t b) {
    return call(rt, rg, "nativeSetRect", "(JIIII)Z", Args().j(r).i(l).i(t).i(rr).i(b)) != 0;
  };
  auto op_rect = [&](int64_t r, int32_t l, int32_t t, int32_t rr, int32_t b, int32_t op) {
    return call(rt, rg, "nativeOp", "(JIIIII)Z", Args().j(r).i(l).i(t).i(rr).i(b).i(op)) != 0;
  };
  auto text = [&](int64_t r) {
    return rt.string_utf8(rt::Handle(call(rt, rg, "nativeToString", "(J)Ljava/lang/String;", Args().j(r))));
  };
  // A Java Region around a native one, for the instance natives.
  auto java = [&](int64_t r) {
    rt::Handle h = rt.alloc(rt.find_class(rg));
    rt::Object& o = rt.nonnull(h, "Region");
    rt::Field* f = o.klass->declared_field("mNativeRegion", "J");
    o.fields.at(f->slot) = uint32_t(uint64_t(r));
    o.fields.at(f->slot + 1) = uint32_t(uint64_t(r) >> 32);
    return h;
  };
  auto is = [&](rt::Handle h, const char* name) { return call(rt, rg, name, "()Z", Args().h(h)) != 0; };

  int64_t a = make();
  CHECK(set_rect(a, 0, 0, 10, 10));
  CHECK(op_rect(a, 5, 5, 15, 15, 2));  // union
  CHECK_EQ(text(a), std::string("SkRegion((0,0,10,5)(0,5,15,10)(5,10,15,15))"));
  rt::GlobalRef ja(rt, java(a));
  CHECK(!is(ja.get(), "isRect"));
  CHECK(is(ja.get(), "isComplex"));
  CHECK_EQ(call(rt, rg, "contains", "(II)Z", Args().h(ja.get()).i(12).i(7)), uint64_t(1));
  CHECK_EQ(call(rt, rg, "contains", "(II)Z", Args().h(ja.get()).i(12).i(2)), uint64_t(0));
  rt::GlobalRef rect(rt, rt.alloc(rt.find_class("Landroid/graphics/Rect;")));
  CHECK_EQ(call(rt, rg, "nativeGetBounds", "(JLandroid/graphics/Rect;)Z", Args().j(a).h(rect.get())), uint64_t(1));
  CHECK_EQ(get_field_i32(rt, rect.get(), "right"), 15);

  // The square minus the union; the union with itself in xor is empty.
  int64_t square = make(), diff = make();
  set_rect(square, 0, 0, 15, 15);
  CHECK_EQ(call(rt, rg, "nativeOp", "(JJJI)Z", Args().j(diff).j(square).j(a).i(0)), uint64_t(1));
  CHECK_EQ(text(diff), std::string("SkRegion((10,0,15,5)(0,10,5,15))"));
  CHECK_EQ(call(rt, rg, "nativeOp", "(JJJI)Z", Args().j(diff).j(a).j(a).i(3)), uint64_t(0));
  rt::GlobalRef jd(rt, java(diff));
  CHECK(is(jd.get(), "isEmpty"));

  // Canonical form: two halves make the same region as the whole.
  int64_t halves = make(), whole = make();
  set_rect(halves, 0, 0, 10, 5);
  op_rect(halves, 0, 5, 10, 10, 2);
  set_rect(whole, 0, 0, 10, 10);
  CHECK_EQ(call(rt, rg, "nativeEquals", "(JJ)Z", Args().j(halves).j(whole)), uint64_t(1));
  rt::GlobalRef jh(rt, java(halves));
  CHECK(is(jh.get(), "isRect"));
  CHECK_EQ(call(rt, rg, "quickContains", "(IIII)Z", Args().h(jh.get()).i(1).i(1).i(9).i(9)), uint64_t(1));
  CHECK_EQ(call(rt, rg, "quickReject", "(IIII)Z", Args().h(jh.get()).i(10).i(0).i(20).i(5)), uint64_t(1));

  // Rect op region (intersect), translate and scale (rounded as roundf).
  rt::GlobalRef r8(rt, rt.alloc(rt.find_class("Landroid/graphics/Rect;")));
  rt::Object& ro = rt.nonnull(r8.get(), "Rect");
  int32_t vals[4] = {2, 2, 8, 8};
  const char* names[4] = {"left", "top", "right", "bottom"};
  for (int i = 0; i < 4; ++i) ro.fields.at(ro.klass->declared_field(names[i], "I")->slot) = uint32_t(vals[i]);
  int64_t inter = make();
  CHECK_EQ(call(rt, rg, "nativeOp", "(JLandroid/graphics/Rect;JI)Z", Args().j(inter).h(r8.get()).j(diff).i(1)), uint64_t(0));
  CHECK_EQ(call(rt, rg, "nativeOp", "(JLandroid/graphics/Rect;JI)Z", Args().j(inter).h(r8.get()).j(a).i(1)), uint64_t(1));
  CHECK_EQ(text(inter), std::string("SkRegion((2,2,8,8))"));
  call(rt, rg, "translate", "(IILandroid/graphics/Region;)V", Args().h(jh.get()).i(5).i(-1).h(rt::kNull));
  CHECK_EQ(text(halves), std::string("SkRegion((5,-1,15,9))"));
  rt::GlobalRef js(rt, java(square));
  call(rt, rg, "scale", "(FLandroid/graphics/Region;)V", Args().h(js.get()).f(0.5f).h(jd.get()));
  CHECK_EQ(text(diff), std::string("SkRegion((0,0,8,8))"));

  // RegionIterator: band by band, left to right, on a copy.
  const char* it = "Landroid/graphics/RegionIterator;";
  int64_t iter = int64_t(call(rt, it, "nativeConstructor", "(J)J", Args().j(a)));
  set_rect(a, 0, 0, 1, 1);
  std::string seen;
  while (call(rt, it, "nativeNext", "(JLandroid/graphics/Rect;)Z", Args().j(iter).h(rect.get()))) {
    seen += std::to_string(get_field_i32(rt, rect.get(), "left")) + "," +
            std::to_string(get_field_i32(rt, rect.get(), "top")) + " ";
  }
  CHECK_EQ(seen, std::string("0,0 0,5 5,10 "));
  CHECK_EQ(thrown(rt, [&] { op_rect(a, 0, 0, 1, 1, 9); }), std::string("java.lang.IllegalArgumentException"));
}

// Interpolator: HWUI's SkiaInterpolator, key frames blended by a unit cubic
// (the default blend is a straight line), frozen at both ends, repeated in
// mirror.
TEST(graphics_interpolator_follows_skia_interpolator) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;
  const char* ip = "Landroid/graphics/Interpolator;";
  rt::GlobalRef values(rt, rt.new_array("[F", 1));
  auto put = [&](float v) { std::memcpy(rt.array(values.get(), "float[]").data.data(), &v, 4); };
  auto got = [&] {
    float v;
    std::memcpy(&v, rt.array(values.get(), "float[]").data.data(), 4);
    return v;
  };
  auto at = [&](int64_t h, int32_t msec) {
    return int32_t(call(rt, ip, "nativeTimeToValues", "(JI[F)I", Args().j(h).i(msec).h(values.get())));
  };
  int64_t h = int64_t(call(rt, ip, "nativeConstructor", "(II)J", Args().i(1).i(2)));
  CHECK(h != 0);
  put(0.0f);
  call(rt, ip, "nativeSetKeyFrame", "(JII[F[F)V", Args().j(h).i(0).i(0).h(values.get()).h(rt::kNull));
  put(10.0f);
  call(rt, ip, "nativeSetKeyFrame", "(JII[F[F)V", Args().j(h).i(1).i(100).h(values.get()).h(rt::kNull));
  CHECK_EQ(at(h, 0), 0);  // Result.NORMAL, on the first key frame
  CHECK_EQ(got(), 0.0f);
  CHECK_EQ(at(h, 50), 0);
  CHECK(std::fabs(got() - 5.0f) < 0.02f);
  CHECK_EQ(at(h, 150), 2);  // Result.FREEZE_END
  CHECK_EQ(got(), 10.0f);
  // Twice, the second time backwards: 150 ms reads as 50 ms.
  call(rt, ip, "nativeSetRepeatMirror", "(JFZ)V", Args().j(h).f(2.0f).z(true));
  CHECK_EQ(at(h, 150), 0);
  CHECK(std::fabs(got() - 5.0f) < 0.02f);
  CHECK_EQ(at(h, 250), 2);
  CHECK_EQ(got(), 10.0f);
  // A blend array shorter than 4 is refused, as AutoJavaFloatArray does.
  rt::GlobalRef short_blend(rt, rt.new_array("[F", 2));
  CHECK_EQ(thrown(rt, [&] {
             call(rt, ip, "nativeSetKeyFrame", "(JII[F[F)V",
                  Args().j(h).i(1).i(100).h(values.get()).h(short_blend.get()));
           }),
           std::string("java.lang.ArrayIndexOutOfBoundsException"));
  call(rt, ip, "nativeDestructor", "(J)V", Args().j(h));
  CHECK_EQ(thrown(rt, [&] { at(h, 0); }), std::string("java.lang.IllegalStateException"));
}

// VectorDrawable: HWUI's tree as a property store, its defaults and property
// layouts, owned by VirtualRefBasePtr (the last reference frees every node).
TEST(graphics_vector_drawable_follows_hwui) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;
  const char* vd = "Landroid/graphics/drawable/VectorDrawable;";
  const char* ref = "Lcom/android/internal/util/VirtualRefBasePtr;";
  auto f32 = [](uint64_t v) {
    float f;
    uint32_t bits = uint32_t(v);
    std::memcpy(&f, &bits, 4);
    return f;
  };
  int64_t root = int64_t(call(rt, vd, "nCreateGroup", "()J"));
  int64_t path = int64_t(call(rt, vd, "nCreateFullPath", "()J"));
  int64_t clip = int64_t(call(rt, vd, "nCreateClipPath", "()J"));
  call(rt, vd, "nAddChild", "(JJ)V", Args().j(root).j(clip));
  call(rt, vd, "nAddChild", "(JJ)V", Args().j(root).j(path));
  CHECK_EQ(f32(call(rt, vd, "nGetScaleX", "(J)F", Args().j(root))), 1.0f);
  call(rt, vd, "nSetRotation", "(JF)V", Args().j(root).f(45));
  call(rt, vd, "nUpdateGroupProperties", "(JFFFFFFF)V", Args().j(root).f(90).f(1).f(2).f(3).f(4).f(5).f(6));
  rt::GlobalRef floats(rt, rt.new_array("[F", 7));
  CHECK_EQ(call(rt, vd, "nGetGroupProperties", "(J[FI)Z", Args().j(root).h(floats.get()).i(7)), uint64_t(1));
  float g[7];
  std::memcpy(g, rt.array(floats.get(), "f").data.data(), sizeof g);
  CHECK(g[0] == 90 && g[3] == 3 && g[6] == 6);

  // FullPathProperties::PrimitiveFields, defaults then updated.
  rt::GlobalRef bytes(rt, rt.new_array("[B", 48));
  CHECK_EQ(call(rt, vd, "nGetFullPathProperties", "(J[BI)Z", Args().j(path).h(bytes.get()).i(48)), uint64_t(1));
  float fields[12];
  std::memcpy(fields, rt.array(bytes.get(), "b").data.data(), 48);
  CHECK(fields[0] == 0 && fields[2] == 1 && fields[4] == 1 && fields[6] == 1 && fields[10] == 4);  // widths, alphas, trim end, miter
  call(rt, vd, "nUpdateFullPathProperties", "(JFIFIFFFFFIII)V",
       Args().j(path).f(2).i(int32_t(0xFF0000FF)).f(0.5f).i(int32_t(0xFF00FF00)).f(0.25f).f(0.1f).f(0.9f).f(0.2f).f(8).i(1).i(2).i(1));
  CHECK_EQ(uint32_t(call(rt, vd, "nGetFillColor", "(J)I", Args().j(path))), uint32_t(0xFF00FF00));
  CHECK_EQ(f32(call(rt, vd, "nGetTrimPathEnd", "(J)F", Args().j(path))), 0.9f);
  call(rt, vd, "nSetStrokeWidth", "(JF)V", Args().j(path).f(3));
  CHECK_EQ(f32(call(rt, vd, "nGetStrokeWidth", "(J)F", Args().j(path))), 3.0f);
  CHECK_EQ(thrown(rt, [&] { call(rt, vd, "nGetFullPathProperties", "(J[BI)Z", Args().j(path).h(bytes.get()).i(40)); }),
           std::string("java.lang.IllegalArgumentException"));
  rt::GlobalRef bad(rt, rt.new_string_utf8("M 1"));
  CHECK_EQ(thrown(rt, [&] { call(rt, vd, "nSetPathString", "(JLjava/lang/String;I)V", Args().j(path).h(bad.get()).i(3)); }),
           std::string("java.lang.IllegalArgumentException"));
  CHECK_EQ(thrown(rt, [&] { call(rt, vd, "nGetRotation", "(J)F", Args().j(path)); }),  // a path is not a group
           std::string("java.lang.IllegalStateException"));

  // The tree: root alpha, a copy keeping the viewport, freed with its nodes.
  int64_t tree = int64_t(call(rt, vd, "nCreateTree", "(J)J", Args().j(root)));
  call(rt, ref, "nIncStrong", "(J)V", Args().j(tree));
  call(rt, vd, "nSetRendererViewportSize", "(JFF)V", Args().j(tree).f(24).f(24));
  CHECK_EQ(call(rt, vd, "nSetRootAlpha", "(JF)Z", Args().j(tree).f(0.5f)), uint64_t(1));
  CHECK_EQ(call(rt, vd, "nSetRootAlpha", "(JF)Z", Args().j(tree).f(0.5f)), uint64_t(0));  // unchanged
  int64_t root2 = int64_t(call(rt, vd, "nCreateGroup", "(J)J", Args().j(root)));
  CHECK_EQ(f32(call(rt, vd, "nGetRotation", "(J)F", Args().j(root2))), 90.0f);
  int64_t tree2 = int64_t(call(rt, vd, "nCreateTreeFromCopy", "(JJ)J", Args().j(tree).j(root2)));
  CHECK_EQ(f32(call(rt, vd, "nGetRootAlpha", "(J)F", Args().j(tree2))), 0.5f);
  call(rt, ref, "nDecStrong", "(J)V", Args().j(tree));
  CHECK_EQ(thrown(rt, [&] { call(rt, vd, "nGetStrokeWidth", "(J)F", Args().j(path)); }),
           std::string("java.lang.IllegalStateException"));
  CHECK_EQ(f32(call(rt, vd, "nGetRotation", "(J)F", Args().j(root2))), 90.0f);  // the copy's tree lives on
}

// NativeInterpolatorFactory: HWUI's uirenderer interpolators (libs/hwui/Interpolator.cpp),
// values computed by hand from its formulas.
TEST(graphics_native_interpolators_follow_hwui) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;
  const char* nif = "Landroid/graphics/animation/NativeInterpolatorFactory;";
  auto make = [&](const char* name, float param) {
    return int64_t(call(rt, nif, name, "(F)J", Args().f(param)));
  };
  auto at = [&](int64_t h, float t) { return bridge::ui_interpolate(h, t).value(); };
  auto near = [](float a, float b) { return std::fabs(a - b) < 1e-5f; };
  int64_t ad = int64_t(call(rt, nif, "createAccelerateDecelerateInterpolator", "()J"));
  CHECK(near(at(ad, 0.25f), 0.1464466f));  // cos(1.25 pi) / 2 + 0.5
  CHECK(near(at(make("createAccelerateInterpolator", 1), 0.5f), 0.25f));
  CHECK(near(at(make("createAccelerateInterpolator", 2), 0.5f), 0.0625f));  // 0.5^(2 * 2)
  CHECK(near(at(make("createAnticipateInterpolator", 2), 0.5f), -0.125f));
  int64_t ao = make("createAnticipateOvershootInterpolator", 2);
  CHECK(near(at(ao, 0.25f), -0.0625f));
  CHECK(near(at(ao, 0.75f), 1.0625f));
  CHECK(near(at(int64_t(call(rt, nif, "createBounceInterpolator", "()J")), 0.5f), 0.7015927f));
  CHECK(near(at(make("createCycleInterpolator", 1), 0.25f), 1.0f));
  CHECK(near(at(make("createDecelerateInterpolator", 1), 0.5f), 0.75f));
  CHECK(near(at(make("createDecelerateInterpolator", 2), 0.5f), 0.9375f));
  CHECK(near(at(int64_t(call(rt, nif, "createLinearInterpolator", "()J")), 0.3f), 0.3f));
  CHECK(near(at(make("createOvershootInterpolator", 2), 0.5f), 1.125f));

  auto array = [&](std::initializer_list<float> v) {
    rt::Handle h = rt.new_array("[F", uint32_t(v.size()));
    std::memcpy(rt.array(h, "float[]").data.data(), v.begin(), v.size() * sizeof(float));
    return h;
  };
  rt::GlobalRef x(rt, array({0, 0.5f, 1})), y(rt, array({0, 0.8f, 1}));
  int64_t path = int64_t(call(rt, nif, "createPathInterpolator", "([F[F)J", Args().h(x.get()).h(y.get())));
  CHECK(near(at(path, 0.25f), 0.4f) && near(at(path, 0.75f), 0.9f) && at(path, 0) == 0 && at(path, 1.5f) == 1);
  rt::GlobalRef shorter(rt, array({0, 1}));
  CHECK_EQ(thrown(rt, [&] { call(rt, nif, "createPathInterpolator", "([F[F)J", Args().h(x.get()).h(shorter.get())); }),
           std::string("java.lang.IllegalStateException"));  // LOG_ALWAYS_FATAL in HWUI
  rt::GlobalRef lut(rt, array({0, 1, 0.5f}));
  int64_t l = int64_t(call(rt, nif, "createLutInterpolator", "([F)J", Args().h(lut.get())));
  CHECK(near(at(l, 0.25f), 0.5f) && at(l, 1) == 0.5f);
  rt::GlobalRef empty(rt, rt.new_array("[F", 0));
  CHECK_EQ(call(rt, nif, "createLutInterpolator", "([F)J", Args().h(empty.get())), uint64_t(0));
}

// AnimatedVectorDrawable's animator set (PropertyValuesAnimatorSet): holders and interpolators
// owned by its animators, a strong reference on the target tree, all released with the set.
TEST(graphics_animated_vector_drawable_animator_set_follows_hwui) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;
  const char* vd = "Landroid/graphics/drawable/VectorDrawable;";
  const char* avd = "Landroid/graphics/drawable/AnimatedVectorDrawable;";
  const char* ref = "Lcom/android/internal/util/VirtualRefBasePtr;";
  const char* nif = "Landroid/graphics/animation/NativeInterpolatorFactory;";
  int64_t root = int64_t(call(rt, vd, "nCreateGroup", "()J"));
  int64_t path = int64_t(call(rt, vd, "nCreateFullPath", "()J"));
  call(rt, vd, "nAddChild", "(JJ)V", Args().j(root).j(path));
  int64_t tree = int64_t(call(rt, vd, "nCreateTree", "(J)J", Args().j(root)));
  call(rt, ref, "nIncStrong", "(J)V", Args().j(tree));

  int64_t set = int64_t(call(rt, avd, "nCreateAnimatorSet", "()J"));
  call(rt, ref, "nIncStrong", "(J)V", Args().j(set));
  int64_t rotation = int64_t(call(rt, avd, "nCreateGroupPropertyHolder", "(JIFF)J", Args().j(root).i(0).f(0).f(90)));
  rt::GlobalRef frames(rt, rt.new_array("[F", 3));
  call(rt, avd, "nSetPropertyHolderData", "(J[FI)V", Args().j(rotation).h(frames.get()).i(3));
  int64_t color = int64_t(call(rt, avd, "nCreatePathColorPropertyHolder", "(JIII)J",
                               Args().j(path).i(0).i(int32_t(0xff000000)).i(-1)));
  CHECK_EQ(thrown(rt, [&] { call(rt, avd, "nSetPropertyHolderData", "(J[FI)V", Args().j(color).h(frames.get()).i(3)); }),
           std::string("java.lang.IllegalStateException"));  // a color holder keeps ints
  CHECK_EQ(thrown(rt, [&] { call(rt, avd, "nSetPropertyHolderData", "(J[FI)V", Args().j(rotation).h(frames.get()).i(4)); }),
           std::string("java.lang.ArrayIndexOutOfBoundsException"));
  CHECK_EQ(thrown(rt, [&] { call(rt, avd, "nCreateGroupPropertyHolder", "(JIFF)J", Args().j(path).i(0).f(0).f(1)); }),
           std::string("java.lang.IllegalStateException"));  // a path is not a group
  int64_t linear = int64_t(call(rt, nif, "createLinearInterpolator", "()J"));
  // Twice more after the first run, 10 ms late: (2 + 1) * 100 + 10.
  call(rt, avd, "nAddAnimator", "(JJJJJII)V", Args().j(set).j(rotation).j(linear).j(10).j(100).i(2).i(1));
  call(rt, avd, "nAddAnimator", "(JJJJJII)V", Args().j(set).j(color).j(0).j(0).j(50).i(-1).i(1));
  call(rt, avd, "nSetVectorDrawableTarget", "(JJ)V", Args().j(set).j(tree));
  auto info = bridge::animator_set_info(set);
  CHECK(info.has_value());
  CHECK_EQ(info->animators, size_t(2));
  CHECK(info->infinite);
  CHECK_EQ(info->tree, tree);
  CHECK_EQ(info->total_durations[0], int64_t(310));
  CHECK_EQ(info->total_durations[1], int64_t(4294967296LL * 50));  // repeat count UINT32_MAX
  CHECK_EQ(info->data_sizes[0], size_t(3));

  // Java lets go of the drawable: the set keeps the tree; then the set goes, and everything with it.
  call(rt, ref, "nDecStrong", "(J)V", Args().j(tree));
  CHECK(bridge::vector_drawable_tree_alive(tree));
  call(rt, ref, "nDecStrong", "(J)V", Args().j(set));
  CHECK(!bridge::animator_set_info(set).has_value());
  CHECK(!bridge::ui_interpolate(linear, 0.5f).has_value());
  CHECK(!bridge::vector_drawable_tree_alive(tree));
}

TEST(graphics_nine_patch_natives) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;
  const char* np = "Landroid/graphics/NinePatch;";

  // isNinePatchChunk with null returns false
  CHECK_EQ(call(rt, np, "isNinePatchChunk", "([B)Z", Args().h(rt::kNull)), uint64_t(0));

  // isNinePatchChunk with short invalid array returns false
  rt::Handle bad_arr = rt.new_array("[B", 10);
  CHECK_EQ(call(rt, np, "isNinePatchChunk", "([B)Z", Args().h(bad_arr)), uint64_t(0));

  // isNinePatchChunk with valid chunk returns true
  auto chunk_data = make_dummy_9patch_chunk();
  rt::Handle good_arr = rt.new_array("[B", uint32_t(chunk_data.size()));
  std::memcpy(rt.array(good_arr, "byte[]").data.data(), chunk_data.data(), chunk_data.size());
  CHECK_EQ(call(rt, np, "isNinePatchChunk", "([B)Z", Args().h(good_arr)), uint64_t(1));

  // validateNinePatchChunk with null throws
  CHECK_EQ(thrown(rt, [&] { call(rt, np, "validateNinePatchChunk", "([B)J", Args().h(rt::kNull)); }),
           std::string("java.lang.RuntimeException"));

  // validateNinePatchChunk with bad array throws
  CHECK_EQ(thrown(rt, [&] { call(rt, np, "validateNinePatchChunk", "([B)J", Args().h(bad_arr)); }),
           std::string("java.lang.RuntimeException"));

  // validateNinePatchChunk with valid chunk returns handle (tag 0x110C)
  uint64_t h = call(rt, np, "validateNinePatchChunk", "([B)J", Args().h(good_arr));
  CHECK_EQ(uint16_t(h >> 48), uint16_t(0x110C));

  // nativeFinalize cleans up handle
  call(rt, np, "nativeFinalize", "(J)V", Args().j(int64_t(h)));
}

TEST(graphics_bitmap_natives) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;
  const char* bm = "Landroid/graphics/Bitmap;";

  // nativeCreate: 4x4 ARGB_8888 bitmap
  rt::Handle bm_obj = rt::Handle(call(rt, bm, "nativeCreate", "([IIIIIIZJ)Landroid/graphics/Bitmap;",
                                      Args().h(rt::kNull).i(0).i(4).i(4).i(4).i(5).z(true).j(0)));
  CHECK(bm_obj != rt::kNull);
  int64_t ptr = get_native_ptr(rt, bm_obj);
  CHECK_EQ(uint16_t(uint64_t(ptr) >> 48), uint16_t(0x110B));

  // Property queries
  CHECK_EQ(call(rt, bm, "nativeRowBytes", "(J)I", Args().j(ptr)), uint64_t(16));
  CHECK_EQ(call(rt, bm, "nativeConfig", "(J)I", Args().j(ptr)), uint64_t(5));
  CHECK_EQ(call(rt, bm, "nativeHasAlpha", "(J)Z", Args().j(ptr)), uint64_t(1));
  CHECK_EQ(call(rt, bm, "nativeIsPremultiplied", "(J)Z", Args().j(ptr)), uint64_t(1));
  CHECK_EQ(call(rt, bm, "nativeGetAllocationByteCount", "(J)I", Args().j(ptr)), uint64_t(64));

  // Pixel read/write
  CHECK_EQ(call(rt, bm, "nativeGetPixel", "(JII)I", Args().j(ptr).i(1).i(2)), uint64_t(0));
  call(rt, bm, "nativeSetPixel", "(JIII)V", Args().j(ptr).i(1).i(2).i(int32_t(0xFF112233)));
  CHECK_EQ(uint32_t(call(rt, bm, "nativeGetPixel", "(JII)I", Args().j(ptr).i(1).i(2))), uint32_t(0xFF112233));

  // Out of bounds checks
  CHECK_EQ(thrown(rt, [&] { call(rt, bm, "nativeGetPixel", "(JII)I", Args().j(ptr).i(10).i(2)); }),
           std::string("java.lang.IllegalArgumentException"));
  CHECK_EQ(thrown(rt, [&] { call(rt, bm, "nativeSetPixel", "(JIII)V", Args().j(ptr).i(1).i(20).i(0)); }),
           std::string("java.lang.IllegalArgumentException"));

  // Erase with color
  call(rt, bm, "nativeErase", "(JI)V", Args().j(ptr).i(int32_t(0xFFAABBCC)));
  CHECK_EQ(uint32_t(call(rt, bm, "nativeGetPixel", "(JII)I", Args().j(ptr).i(0).i(0))), uint32_t(0xFFAABBCC));
  CHECK_EQ(uint32_t(call(rt, bm, "nativeGetPixel", "(JII)I", Args().j(ptr).i(3).i(3))), uint32_t(0xFFAABBCC));

  // Copy and sameAs
  rt::Handle copy_obj = rt::Handle(call(rt, bm, "nativeCopy", "(JIZ)Landroid/graphics/Bitmap;",
                                        Args().j(ptr).i(5).z(true)));
  int64_t copy_ptr = get_native_ptr(rt, copy_obj);
  CHECK_EQ(call(rt, bm, "nativeSameAs", "(JJ)Z", Args().j(ptr).j(copy_ptr)), uint64_t(1));

  call(rt, bm, "nativeSetPixel", "(JIII)V", Args().j(copy_ptr).i(0).i(0).i(0));
  CHECK_EQ(call(rt, bm, "nativeSameAs", "(JJ)Z", Args().j(ptr).j(copy_ptr)), uint64_t(0));

  // nativeGetNativeFinalizer returns non-zero
  CHECK(call(rt, bm, "nativeGetNativeFinalizer", "()J") != 0);

  // Recycle
  call(rt, bm, "nativeRecycle", "(J)V", Args().j(ptr));
  call(rt, bm, "nativeRecycle", "(J)V", Args().j(copy_ptr));
}

TEST(graphics_image_decoder_png_and_ninepatch) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;
  const char* id = "Landroid/graphics/ImageDecoder;";
  const char* bm = "Landroid/graphics/Bitmap;";

  auto patch = make_dummy_9patch_chunk();
  auto png = make_png_rgba(4, 4, 0xFF4488CC, patch);

  rt::Handle png_arr = rt.new_array("[B", uint32_t(png.size()));
  std::memcpy(rt.array(png_arr, "byte[]").data.data(), png.data(), png.size());

  // nCreate([BIIZLandroid/graphics/ImageDecoder$Source;)
  rt::Handle dec_obj = rt::Handle(call(rt, id, "nCreate", "([BIIZLandroid/graphics/ImageDecoder$Source;)Landroid/graphics/ImageDecoder;",
                                       Args().h(png_arr).i(0).i(int32_t(png.size())).z(false).h(rt::kNull)));
  CHECK(dec_obj != rt::kNull);
  int64_t dec_ptr = get_native_ptr(rt, dec_obj, "Landroid/graphics/ImageDecoder;");
  CHECK_EQ(uint16_t(uint64_t(dec_ptr) >> 48), uint16_t(0x110D));

  // Size query
  rt::Handle size_obj = rt::Handle(call(rt, id, "nGetSampledSize", "(JI)Landroid/util/Size;", Args().j(dec_ptr).i(1)));
  CHECK_EQ(get_field_i32(rt, size_obj, "mWidth"), 4);
  CHECK_EQ(get_field_i32(rt, size_obj, "mHeight"), 4);

  // Decode to Bitmap
  rt::Handle bm_obj = rt::Handle(call(rt, id, "nDecodeBitmap",
                                      "(JLandroid/graphics/ImageDecoder;IILandroid/graphics/Rect;IIJJ)Landroid/graphics/Bitmap;",
                                      Args().j(dec_ptr).h(dec_obj).i(4).i(4).h(rt::kNull).i(0).i(0).j(0).j(0)));
  CHECK(bm_obj != rt::kNull);
  int64_t bm_ptr = get_native_ptr(rt, bm_obj, "Landroid/graphics/Bitmap;");
  CHECK_EQ(uint32_t(call(rt, bm, "nativeGetPixel", "(JII)I", Args().j(bm_ptr).i(1).i(1))), uint32_t(0xFF4488CC));

  // Verify 9-patch chunk was attached to Bitmap
  rt::Object& bm_o = rt.nonnull(bm_obj, "Bitmap");
  rt::Field* f_chunk = bm_o.klass->declared_field("mNinePatchChunk", "[B");
  CHECK(f_chunk != nullptr);
  rt::Handle chunk_h = bm_o.fields.at(f_chunk->slot);
  CHECK(chunk_h != rt::kNull);
  CHECK_EQ(rt.array(chunk_h, "byte[]").length, uint32_t(patch.size()));
  // As Res_png_9patch::deserialize leaves it: an application may read these bytes itself.
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(rt.array(chunk_h, "byte[]").data.data());
  CHECK_EQ(int(bytes[0]), 1);    // wasDeserialized
  CHECK_EQ(int(bytes[4]), 32);   // xDivsOffset
  CHECK_EQ(int(bytes[8]), 40);   // yDivsOffset
  CHECK_EQ(int(bytes[28]), 48);  // colorsOffset

  // Close decoder
  call(rt, id, "nClose", "(J)V", Args().j(dec_ptr));
}

// The decoder as the host reads frames back (`image probe`): a PNG written by
// miniz as `exec --frame-out` writes them, RGBA rows, read as 0xAARRGGBB.
// The formats other than PNG that SkCodec decodes for BitmapFactory and ImageDecoder, through
// the platform's codecs (image_codecs.cpp): exact colours for the lossless ones, straight alpha,
// the MIME type BitmapFactory reports; a format Android does not decode (TIFF) is refused.
TEST(graphics_platform_codecs_decode_other_formats) {
  // webp: 40 bytes
  const uint8_t kWebp[] = {82,73,70,70,32,0,0,0,87,69,66,80,86,80,56,76,19,0,0,0,47,3,64,0,16,15,16,251,63,255,15,252,143,10,101,136,232,127,0,0};
  // gif: 48 bytes
  const uint8_t kGif[] = {71,73,70,56,55,97,4,0,2,0,129,0,0,255,0,0,0,0,255,0,0,0,0,0,0,44,0,0,0,0,4,0,2,0,0,8,9,0,1,0,8,16,64,32,193,128,0,59};
  // bmp: 78 bytes
  const uint8_t kBmp[] = {66,77,78,0,0,0,0,0,0,0,54,0,0,0,40,0,0,0,4,0,0,0,2,0,0,0,1,0,24,0,0,0,0,0,24,0,0,0,196,14,0,0,196,14,0,0,0,0,0,0,0,0,0,0,0,0,255,0,0,255,255,0,0,255,0,0,0,0,255,0,0,255,255,0,0,255,0,0};
  // jpeg: 634 bytes
  const uint8_t kJpeg[] = {255,216,255,224,0,16,74,70,73,70,0,1,1,0,0,1,0,1,0,0,255,219,0,67,0,2,1,1,1,1,1,2,1,1,1,2,2,2,2,2,4,3,2,2,2,2,5,4,4,3,4,6,5,6,6,6,5,6,6,6,7,9,8,6,7,9,7,6,6,8,11,8,9,10,10,10,10,10,6,8,11,12,11,10,12,9,10,10,10,255,219,0,67,1,2,2,2,2,2,2,5,3,3,5,10,7,6,7,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,255,192,0,17,8,0,16,0,16,3,1,34,0,2,17,1,3,17,1,255,196,0,31,0,0,1,5,1,1,1,1,1,1,0,0,0,0,0,0,0,0,1,2,3,4,5,6,7,8,9,10,11,255,196,0,181,16,0,2,1,3,3,2,4,3,5,5,4,4,0,0,1,125,1,2,3,0,4,17,5,18,33,49,65,6,19,81,97,7,34,113,20,50,129,145,161,8,35,66,177,193,21,82,209,240,36,51,98,114,130,9,10,22,23,24,25,26,37,38,39,40,41,42,52,53,54,55,56,57,58,67,68,69,70,71,72,73,74,83,84,85,86,87,88,89,90,99,100,101,102,103,104,105,106,115,116,117,118,119,120,121,122,131,132,133,134,135,136,137,138,146,147,148,149,150,151,152,153,154,162,163,164,165,166,167,168,169,170,178,179,180,181,182,183,184,185,186,194,195,196,197,198,199,200,201,202,210,211,212,213,214,215,216,217,218,225,226,227,228,229,230,231,232,233,234,241,242,243,244,245,246,247,248,249,250,255,196,0,31,1,0,3,1,1,1,1,1,1,1,1,1,0,0,0,0,0,0,1,2,3,4,5,6,7,8,9,10,11,255,196,0,181,17,0,2,1,2,4,4,3,4,7,5,4,4,0,1,2,119,0,1,2,3,17,4,5,33,49,6,18,65,81,7,97,113,19,34,50,129,8,20,66,145,161,177,193,9,35,51,82,240,21,98,114,209,10,22,36,52,225,37,241,23,24,25,26,38,39,40,41,42,53,54,55,56,57,58,67,68,69,70,71,72,73,74,83,84,85,86,87,88,89,90,99,100,101,102,103,104,105,106,115,116,117,118,119,120,121,122,130,131,132,133,134,135,136,137,138,146,147,148,149,150,151,152,153,154,162,163,164,165,166,167,168,169,170,178,179,180,181,182,183,184,185,186,194,195,196,197,198,199,200,201,202,210,211,212,213,214,215,216,217,218,226,227,228,229,230,231,232,233,234,242,243,244,245,246,247,248,249,250,255,218,0,12,3,1,0,2,17,3,17,0,63,0,249,126,138,40,175,196,207,245,0,255,217};
  // tiff: 186 bytes
  const uint8_t kTiff[] = {73,73,42,0,8,0,0,0,11,0,0,1,4,0,1,0,0,0,4,0,0,0,1,1,4,0,1,0,0,0,2,0,0,0,2,1,3,0,4,0,0,0,146,0,0,0,3,1,3,0,1,0,0,0,1,0,0,0,6,1,3,0,1,0,0,0,2,0,0,0,17,1,4,0,1,0,0,0,154,0,0,0,21,1,3,0,1,0,0,0,4,0,0,0,22,1,4,0,1,0,0,0,2,0,0,0,23,1,4,0,1,0,0,0,32,0,0,0,28,1,3,0,1,0,0,0,1,0,0,0,82,1,3,0,1,0,0,0,2,0,0,0,0,0,0,0,8,0,8,0,8,0,8,0,255,0,0,255,255,0,0,255,0,0,255,128,0,0,255,128,255,0,0,255,255,0,0,255,0,0,255,128,0,0,255,128};
  struct Case {
    const uint8_t* data;
    size_t size;
    const char* mime;
    uint32_t width, height, left, right;
  };
  const Case cases[] = {
      {kWebp, sizeof kWebp, "image/webp", 4, 2, 0xFFFF0000u, 0x800000FFu},
      {kGif, sizeof kGif, "image/gif", 4, 2, 0xFFFF0000u, 0xFF0000FFu},
      {kBmp, sizeof kBmp, "image/bmp", 4, 2, 0xFFFF0000u, 0xFF0000FFu},
  };
  // GIF, BMP and JPEG come with every Windows; WebP not with Windows Server (the CI), where
  // such an image decodes to null as on a device without the codec.
  CHECK(bridge::platform_codec_available("image/gif"));
  CHECK(bridge::platform_codec_available("image/jpeg"));
  CHECK(!bridge::platform_codec_available("image/tiff"));
  for (const Case& c : cases) {
    bridge::DecodedImage d;
    if (!bridge::platform_codec_available(c.mime)) {
      CHECK(!bridge::decode_with_platform_codec(c.data, c.size, d));
      continue;
    }
    bool decoded = bridge::decode_with_platform_codec(c.data, c.size, d);
    if (!decoded) std::fprintf(stderr, "%s : %s\n", c.mime, bridge::platform_codec_last_error().c_str());
    CHECK(decoded);
    CHECK_EQ(d.mime, std::string(c.mime));
    CHECK_EQ(d.width, c.width);
    CHECK_EQ(d.height, c.height);
    CHECK_EQ(d.pixels.size(), size_t(8));
    CHECK_EQ(d.pixels[0], c.left);
    CHECK_EQ(d.pixels[7], c.right);
  }
  // JPEG is lossy: (200, 40, 40) within a few levels.
  bridge::DecodedImage jpeg;
  CHECK(bridge::decode_with_platform_codec(kJpeg, sizeof kJpeg, jpeg));
  CHECK_EQ(jpeg.mime, std::string("image/jpeg"));
  CHECK_EQ(jpeg.width, 16u);
  CHECK_EQ(jpeg.height, 16u);
  uint32_t p = jpeg.pixels[8 * 16 + 8];
  CHECK_EQ(p >> 24, 0xFFu);
  CHECK(std::abs(int((p >> 16) & 0xFF) - 200) <= 4);
  CHECK(std::abs(int((p >> 8) & 0xFF) - 40) <= 4);
  CHECK(std::abs(int(p & 0xFF) - 40) <= 4);
  bridge::DecodedImage refused;
  CHECK(!bridge::decode_with_platform_codec(kTiff, sizeof kTiff, refused));
  CHECK(!bridge::decode_with_platform_codec(kJpeg, 100, refused));
}

TEST(graphics_decode_png_pixels_reads_frames) {
  const int w = 5, h = 3;
  std::vector<uint8_t> rgba(size_t(w) * h * 4, 0);
  auto put = [&](int x, int y, uint32_t argb) {
    uint8_t* p = &rgba[(size_t(y) * w + x) * 4];
    p[0] = uint8_t(argb >> 16), p[1] = uint8_t(argb >> 8), p[2] = uint8_t(argb), p[3] = uint8_t(argb >> 24);
  };
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) put(x, y, 0xFFEDEDF6);
  }
  put(0, 0, 0xFF1A1B20);
  put(4, 0, 0xFF787A84);
  put(2, 1, 0x80102030);
  put(4, 2, 0xFF30323A);
  size_t length = 0;
  void* png = tdefl_write_image_to_png_file_in_memory_ex(rgba.data(), w, h, 4, &length, 6, MZ_FALSE);
  CHECK(png != nullptr);
  std::vector<uint8_t> bytes(static_cast<uint8_t*>(png), static_cast<uint8_t*>(png) + length);
  mz_free(png);

  bridge::DecodedPng decoded;
  CHECK(bridge::decode_png_pixels(bytes.data(), bytes.size(), decoded));
  CHECK_EQ(decoded.width, uint32_t(w));
  CHECK_EQ(decoded.height, uint32_t(h));
  CHECK_EQ(decoded.pixels.size(), size_t(w) * h);
  auto at = [&](int x, int y) { return decoded.pixels[size_t(y) * w + x]; };
  CHECK_EQ(at(0, 0), uint32_t(0xFF1A1B20));
  CHECK_EQ(at(4, 0), uint32_t(0xFF787A84));
  CHECK_EQ(at(2, 1), uint32_t(0x80102030));  // unpremultiplied, as stored
  CHECK_EQ(at(4, 2), uint32_t(0xFF30323A));
  CHECK_EQ(at(3, 2), uint32_t(0xFFEDEDF6));

  // Not a PNG, or cut short: refused.
  bridge::DecodedPng refused;
  CHECK(!bridge::decode_png_pixels(bytes.data() + 1, bytes.size() - 1, refused));
  CHECK(!bridge::decode_png_pixels(bytes.data(), bytes.size() / 2, refused));
}

// PNGs as aapt2 writes them for small icons (ic_add_white_24dp: grey, 1 bit, tRNS) and the
// other forms of the specification: sub-byte depths, palettes, 16 bits, Adam7.
namespace {
std::vector<uint8_t> make_png(uint32_t w, uint32_t h, uint8_t depth, uint8_t type, uint8_t interlace,
                              const std::vector<uint8_t>& raw, const std::vector<uint8_t>& plte = {},
                              const std::vector<uint8_t>& trns = {}) {
  std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  auto chunk = [&](const char* type_name, const std::vector<uint8_t>& data) {
    uint32_t n = uint32_t(data.size());
    for (int s = 24; s >= 0; s -= 8) png.push_back(uint8_t(n >> s));
    size_t start = png.size();
    png.insert(png.end(), type_name, type_name + 4);
    png.insert(png.end(), data.begin(), data.end());
    uint32_t crc = uint32_t(mz_crc32(MZ_CRC32_INIT, png.data() + start, png.size() - start));
    for (int s = 24; s >= 0; s -= 8) png.push_back(uint8_t(crc >> s));
  };
  std::vector<uint8_t> ihdr = {uint8_t(w >> 24), uint8_t(w >> 16), uint8_t(w >> 8), uint8_t(w),
                               uint8_t(h >> 24), uint8_t(h >> 16), uint8_t(h >> 8), uint8_t(h),
                               depth, type, 0, 0, interlace};
  chunk("IHDR", ihdr);
  if (!plte.empty()) chunk("PLTE", plte);
  if (!trns.empty()) chunk("tRNS", trns);
  mz_ulong len = mz_compressBound(mz_ulong(raw.size()));
  std::vector<uint8_t> z(len);
  CHECK(mz_compress(z.data(), &len, raw.data(), mz_ulong(raw.size())) == MZ_OK);
  z.resize(len);
  chunk("IDAT", z);
  chunk("IEND", {});
  return png;
}
}  // namespace

TEST(graphics_decode_png_every_depth_and_interlace) {
  // Grey, 1 bit, tRNS 0: the black samples are transparent, the others white.
  {
    std::vector<uint8_t> raw = {0, 0xAA, 0x80, 0, 0xFF, 0xC0};  // filter byte + 10 bits per row
    auto png = make_png(10, 2, 1, 0, 0, raw, {}, {0, 0});
    bridge::DecodedPng d;
    CHECK(bridge::decode_png_pixels(png.data(), png.size(), d));
    CHECK_EQ(d.width, uint32_t(10));
    for (int x = 0; x < 10; ++x) {
      CHECK_EQ(d.pixels[size_t(x)], x % 2 == 0 ? uint32_t(0xFFFFFFFF) : uint32_t(0));
      CHECK_EQ(d.pixels[size_t(10 + x)], uint32_t(0xFFFFFFFF));
    }
  }
  // Grey, 2 and 4 bits: bit replication (1 -> 0x55, 0xA -> 0xAA).
  {
    auto png2 = make_png(4, 1, 2, 0, 0, {0, 0x1B});  // 0, 1, 2, 3
    auto png4 = make_png(2, 1, 4, 0, 0, {0, 0xA5});
    bridge::DecodedPng d2, d4;
    CHECK(bridge::decode_png_pixels(png2.data(), png2.size(), d2));
    CHECK(bridge::decode_png_pixels(png4.data(), png4.size(), d4));
    CHECK_EQ(d2.pixels[0], uint32_t(0xFF000000));
    CHECK_EQ(d2.pixels[1], uint32_t(0xFF555555));
    CHECK_EQ(d2.pixels[2], uint32_t(0xFFAAAAAA));
    CHECK_EQ(d2.pixels[3], uint32_t(0xFFFFFFFF));
    CHECK_EQ(d4.pixels[0], uint32_t(0xFFAAAAAA));
    CHECK_EQ(d4.pixels[1], uint32_t(0xFF555555));
  }
  // Palette, 2 bits, tRNS shorter than the palette: the other entries are opaque.
  {
    std::vector<uint8_t> plte = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80, 0x90, 0xA0, 0xB0, 0xC0};
    auto png = make_png(4, 1, 2, 3, 0, {0, 0x1B}, plte, {0x00, 0x80});
    bridge::DecodedPng d;
    CHECK(bridge::decode_png_pixels(png.data(), png.size(), d));
    CHECK_EQ(d.pixels[0], uint32_t(0x00102030));
    CHECK_EQ(d.pixels[1], uint32_t(0x80405060));
    CHECK_EQ(d.pixels[2], uint32_t(0xFF708090));
    CHECK_EQ(d.pixels[3], uint32_t(0xFFA0B0C0));
  }
  // RGB, 16 bits, tRNS: the key colour is transparent, the high bytes are kept.
  {
    std::vector<uint8_t> raw = {0, 0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xFF, 0x00, 0x80, 0x00, 0x01, 0x00};
    auto png = make_png(2, 1, 16, 2, 0, raw, {}, {0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC});
    bridge::DecodedPng d;
    CHECK(bridge::decode_png_pixels(png.data(), png.size(), d));
    CHECK_EQ(d.pixels[0], uint32_t(0x0012569A));
    CHECK_EQ(d.pixels[1], uint32_t(0xFFFF8001));
  }
  // Grey, 8 bits, Adam7, 3x3: passes 1 (0,0), 4 (2,0), 5 (0,2)(2,2), 6 (1,0)(1,2), 7 row 1.
  {
    auto v = [](int x, int y) { return uint8_t(10 * y + x + 1); };
    std::vector<uint8_t> raw = {0, v(0, 0),                 // pass 1
                                0, v(2, 0),                 // pass 4
                                0, v(0, 2), v(2, 2),        // pass 5
                                0, v(1, 0), 0, v(1, 2),     // pass 6
                                0, v(0, 1), v(1, 1), v(2, 1)};  // pass 7
    auto png = make_png(3, 3, 8, 0, 1, raw);
    bridge::DecodedPng d;
    CHECK(bridge::decode_png_pixels(png.data(), png.size(), d));
    for (int y = 0; y < 3; ++y) {
      for (int x = 0; x < 3; ++x) {
        uint32_t g = v(x, y);
        CHECK_EQ(d.pixels[size_t(y) * 3 + x], 0xFF000000u | (g << 16) | (g << 8) | g);
      }
    }
  }
  // Depths the specification forbids for a colour type are refused.
  {
    auto bad = make_png(1, 1, 4, 2, 0, {0, 0, 0});  // RGB at 4 bits
    bridge::DecodedPng d;
    CHECK(!bridge::decode_png_pixels(bad.data(), bad.size(), d));
  }
}

TEST(graphics_rendernode_3d_transform) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;
  const char* rn = "Landroid/graphics/RenderNode;";
  const char* mx = "Landroid/graphics/Matrix;";
  const char* ex = "Landroid/graphics/Matrix$ExtraNatives;";

  int64_t node = int64_t(call(rt, rn, "nCreate", "(Ljava/lang/String;)J", Args().h(rt::kNull)));
  CHECK(node != 0);
  int64_t m = int64_t(call(rt, ex, "nCreate", "(J)J", Args().j(0)));
  int64_t inv = int64_t(call(rt, ex, "nCreate", "(J)J", Args().j(0)));

  call(rt, rn, "nSetLeftTopRightBottom", "(JIIII)Z", Args().j(node).i(0).i(0).i(200).i(200));

  // Without 3D rotation, transform matrix is 2D affine
  call(rt, rn, "nSetTranslationX", "(JF)Z", Args().j(node).f(10.0f));
  call(rt, rn, "nSetTranslationY", "(JF)Z", Args().j(node).f(20.0f));
  call(rt, rn, "nSetRotation", "(JF)Z", Args().j(node).f(90.0f));
  call(rt, rn, "nGetTransformMatrix", "(JJ)V", Args().j(node).j(m));

  auto values = [&](int64_t mat) {
    rt::GlobalRef arr(rt, rt.new_array("[F", 9));
    call(rt, mx, "nGetValues", "(J[F)V", Args().j(mat).h(arr.get()));
    std::vector<float> v(9);
    std::memcpy(v.data(), rt.array(arr.get(), "f").data.data(), 36);
    return v;
  };

  std::vector<float> v2d = values(m);
  CHECK(std::fabs(v2d[6]) < 1e-5f);          // persp0 == 0
  CHECK(std::fabs(v2d[7]) < 1e-5f);          // persp1 == 0
  CHECK(std::fabs(v2d[8] - 1.0f) < 1e-5f);  // persp2 == 1

  // With 3D rotation (rotationX / rotationY), perspective components become non-zero
  call(rt, rn, "nSetRotationX", "(JF)Z", Args().j(node).f(30.0f));
  call(rt, rn, "nSetRotationY", "(JF)Z", Args().j(node).f(45.0f));
  call(rt, rn, "nGetTransformMatrix", "(JJ)V", Args().j(node).j(m));

  std::vector<float> v3d = values(m);
  // Persp components are non-zero due to Sk3DView camera projection
  CHECK(std::fabs(v3d[6]) > 1e-6f || std::fabs(v3d[7]) > 1e-6f);

  // Inverse transform matrix
  call(rt, rn, "nGetInverseTransformMatrix", "(JJ)V", Args().j(node).j(inv));
  // Concat transform with inverse should give identity (within floating point precision)
  call(rt, mx, "nPostConcat", "(JJ)V", Args().j(m).j(inv));
  std::vector<float> ident = values(m);
  CHECK(std::fabs(ident[0] - 1.0f) < 1e-4f);
  CHECK(std::fabs(ident[1]) < 1e-4f);
  CHECK(std::fabs(ident[2]) < 1e-4f);
  CHECK(std::fabs(ident[3]) < 1e-4f);
  CHECK(std::fabs(ident[4] - 1.0f) < 1e-4f);
  CHECK(std::fabs(ident[5]) < 1e-4f);
  CHECK(std::fabs(ident[6]) < 1e-4f);
  CHECK(std::fabs(ident[7]) < 1e-4f);
  CHECK(std::fabs(ident[8] - 1.0f) < 1e-4f);
}

TEST(graphics_runtime_shader) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;
  const char* rts = "Landroid/graphics/RuntimeShader;";

  // Invalid AGSL syntax throws IllegalArgumentException
  rt::GlobalRef bad_src(rt, rt.new_string_utf8("invalid syntax;"));
  CHECK_EQ(thrown(rt, [&] { call(rt, rts, "nativeCreateBuilder", "(Ljava/lang/String;)J", Args().h(bad_src.get())); }),
           std::string("java.lang.IllegalArgumentException"));

  // Valid AGSL with uniforms
  const char* src = R"(
    uniform float u_scale;
    uniform float4 u_color;
    uniform int u_mode;
    vec4 main(vec2 coords) {
      return u_color * u_scale;
    }
  )";
  rt::GlobalRef agsl(rt, rt.new_string_utf8(src));
  int64_t builder = int64_t(call(rt, rts, "nativeCreateBuilder", "(Ljava/lang/String;)J", Args().h(agsl.get())));
  CHECK(builder != 0);

  // Update float uniform (single float / count 1)
  rt::GlobalRef u_scale(rt, rt.new_string_utf8("u_scale"));
  call(rt, rts, "nativeUpdateUniforms", "(JLjava/lang/String;FFFFI)V",
       Args().j(builder).h(u_scale.get()).f(1.0f).f(0.0f).f(0.0f).f(0.0f).i(1));

  // Update float array (u_color, 4 floats)
  rt::GlobalRef u_color(rt, rt.new_string_utf8("u_color"));
  rt::GlobalRef color_arr(rt, rt.new_array("[F", 4));
  float c_vals[4] = {0.5f, 0.25f, 0.75f, 1.0f};
  std::memcpy(rt.array(color_arr.get(), "f").data.data(), c_vals, 16);
  call(rt, rts, "nativeUpdateUniforms", "(JLjava/lang/String;[FZ)V",
       Args().j(builder).h(u_color.get()).h(color_arr.get()).z(false));

  // Update int uniform
  rt::GlobalRef u_mode(rt, rt.new_string_utf8("u_mode"));
  call(rt, rts, "nativeUpdateUniforms", "(JLjava/lang/String;IIIII)V",
       Args().j(builder).h(u_mode.get()).i(2).i(0).i(0).i(0).i(1));

  // Create SkShader from builder
  int64_t shader = int64_t(call(rt, rts, "nativeCreateShader", "(JJ)J", Args().j(builder).j(0)));
  CHECK(shader != 0);

  // Render using this shader onto a Canvas
  const char* cv = "Landroid/graphics/Canvas;";
  const char* bc = "Landroid/graphics/BaseCanvas;";
  const char* pt = "Landroid/graphics/Paint;";
  const char* bmc = "Landroid/graphics/Bitmap;";
  rt::Handle bm = rt::Handle(call(rt, bmc, "nativeCreate", "([IIIIIIZJ)Landroid/graphics/Bitmap;",
                                  Args().h(rt::kNull).i(0).i(10).i(10).i(10).i(5).z(true).j(0)));
  rt::GlobalRef keep(rt, bm);
  int64_t bitmap = get_native_ptr(rt, bm);
  int64_t c = int64_t(call(rt, cv, "nInitRaster", "(J)J", Args().j(bitmap)));
  int64_t paint = int64_t(call(rt, pt, "nInit", "()J"));
  call(rt, pt, "nSetShader", "(JJ)J", Args().j(paint).j(shader));
  call(rt, bc, "nDrawRect", "(JFFFFJ)V", Args().j(c).f(0).f(0).f(10).f(10).j(paint));

  // Pixel check: u_color (0.5, 0.25, 0.75, 1.0) * 1.0 => (128, 64, 191, 255)
  uint32_t px = uint32_t(call(rt, bmc, "nativeGetPixel", "(JII)I", Args().j(bitmap).i(5).i(5)));
  CHECK_EQ(px >> 24 & 0xFF, 0xFFu);
  CHECK(std::abs(int(px >> 16 & 0xFF) - 128) <= 2);
  CHECK(std::abs(int(px >> 8 & 0xFF) - 64) <= 2);
  CHECK(std::abs(int(px & 0xFF) - 191) <= 2);
}

TEST(graphics_runtime_color_filter) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;
  const char* rcf = "Landroid/graphics/RuntimeColorFilter;";

  // Valid AGSL color filter: takes in_color, inverts rgb, keeps alpha
  const char* src = R"(
    uniform float u_factor;
    vec4 main(vec4 in_color) {
      return vec4((1.0 - in_color.rgb) * u_factor, in_color.a);
    }
  )";
  rt::GlobalRef agsl(rt, rt.new_string_utf8(src));
  int64_t filter = int64_t(call(rt, rcf, "nativeCreateRuntimeColorFilter", "(Ljava/lang/String;)J",
                                Args().h(agsl.get())));
  CHECK(filter != 0);

  // Update uniform float
  rt::GlobalRef u_factor(rt, rt.new_string_utf8("u_factor"));
  call(rt, rcf, "nativeUpdateUniforms", "(JLjava/lang/String;FFFFI)V",
       Args().j(filter).h(u_factor.get()).f(1.0f).f(0.0f).f(0.0f).f(0.0f).i(1));

  // Render on canvas with this color filter
  const char* cv = "Landroid/graphics/Canvas;";
  const char* bc = "Landroid/graphics/BaseCanvas;";
  const char* pt = "Landroid/graphics/Paint;";
  const char* bmc = "Landroid/graphics/Bitmap;";
  rt::Handle bm = rt::Handle(call(rt, bmc, "nativeCreate", "([IIIIIIZJ)Landroid/graphics/Bitmap;",
                                  Args().h(rt::kNull).i(0).i(10).i(10).i(10).i(5).z(true).j(0)));
  rt::GlobalRef keep(rt, bm);
  int64_t bitmap = get_native_ptr(rt, bm);
  int64_t c = int64_t(call(rt, cv, "nInitRaster", "(J)J", Args().j(bitmap)));
  int64_t paint = int64_t(call(rt, pt, "nInit", "()J"));
  // Source color: Red 0xFFFF0000
  call(rt, pt, "nSetColor", "(JI)V", Args().j(paint).i(int32_t(0xFFFF0000)));
  call(rt, pt, "nSetColorFilter", "(JJ)J", Args().j(paint).j(filter));
  call(rt, bc, "nDrawRect", "(JFFFFJ)V", Args().j(c).f(0).f(0).f(10).f(10).j(paint));

  // Inverted color: 1.0 - (1.0, 0.0, 0.0) => (0.0, 1.0, 1.0), i.e. Cyan 0xFF00FFFF
  uint32_t px = uint32_t(call(rt, bmc, "nativeGetPixel", "(JII)I", Args().j(bitmap).i(5).i(5)));
  CHECK_EQ(px >> 24 & 0xFF, 0xFFu);
  CHECK(std::abs(int(px >> 16 & 0xFF) - 0) <= 2);
  CHECK(std::abs(int(px >> 8 & 0xFF) - 255) <= 2);
  CHECK(std::abs(int(px & 0xFF) - 255) <= 2);
}

TEST(graphics_canvas_draw_glyphs) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;
  const char* cv = "Landroid/graphics/Canvas;";
  const char* bc = "Landroid/graphics/BaseCanvas;";
  const char* pt = "Landroid/graphics/Paint;";
  const char* bmc = "Landroid/graphics/Bitmap;";
  const char* fb = "Landroid/graphics/fonts/Font$Builder;";

  // Build a synthetic TrueType font in memory
  test::TestFont tf;
  tf.glyphs = {
      {0, 500, 50, 0, 450, 700},
      {U'A', 550, 10, 0, 540, 700},
      {U'x', 500, 20, 0, 480, 480},
  };
  std::vector<uint8_t> ttf = tf.build();
  int32_t ttf_size = int32_t(ttf.size());
  int64_t data = bridge::native_wrap(rt, std::move(ttf), false);

  rt::GlobalRef buffer(rt, rt.alloc(rt.find_class("Ljava/nio/Buffer;")));
  rt::Object& b = rt.nonnull(buffer.get(), "b");
  rt::Field* address = b.klass->declared_field("address", "J");
  rt::Field* capacity = b.klass->declared_field("capacity", "I");
  b.fields.at(address->slot) = uint32_t(data);
  b.fields.at(address->slot + 1) = uint32_t(uint64_t(data) >> 32);
  b.fields.at(capacity->slot) = ttf_size;

  int64_t font_builder = int64_t(call(rt, fb, "nInitBuilder", "()J"));
  int64_t font = int64_t(call(rt, fb, "nBuild", "(JLjava/nio/ByteBuffer;Ljava/lang/String;Ljava/lang/String;IZI)J",
                              Args().j(font_builder).h(buffer.get()).h(rt.new_string_utf8("/system/fonts/Test.ttf"))
                                  .h(rt.new_string_utf8("en")).i(400).i(0).i(0)));
  CHECK(font != 0);
  CHECK(bridge::font_skia_typeface(rt, font) != nullptr);

  rt::Handle bm = rt::Handle(call(rt, bmc, "nativeCreate", "([IIIIIIZJ)Landroid/graphics/Bitmap;",
                                  Args().h(rt::kNull).i(0).i(32).i(32).i(32).i(5).z(true).j(0)));
  rt::GlobalRef keep(rt, bm);
  int64_t bitmap = get_native_ptr(rt, bm);
  int64_t c = int64_t(call(rt, cv, "nInitRaster", "(J)J", Args().j(bitmap)));
  int64_t paint = int64_t(call(rt, pt, "nInit", "()J"));
  call(rt, pt, "nSetColor", "(JI)V", Args().j(paint).i(int32_t(0xFFFF0000)));
  call(rt, pt, "nSetTextSize", "(JF)V", Args().j(paint).f(20.0f));
  call(rt, pt, "nSetAntiAlias", "(JZ)V", Args().j(paint).z(true));

  // Clear canvas to white
  call(rt, bc, "nDrawColor", "(JII)V", Args().j(c).i(int32_t(0xFFFFFFFF)).i(3));

  // Array of glyph IDs (1 glyph: 'A', ID 1)
  rt::GlobalRef glyphs(rt, rt.new_array("[I", 1));
  int32_t g_val = 1;
  std::memcpy(rt.array(glyphs.get(), "i").data.data(), &g_val, 4);

  // Array of positions (x=2.0f, y=24.0f)
  rt::GlobalRef positions(rt, rt.new_array("[F", 2));
  float p_vals[2] = {2.0f, 24.0f};
  std::memcpy(rt.array(positions.get(), "f").data.data(), p_vals, 8);

  call(rt, bc, "nDrawGlyphs", "(J[I[FIIIJJ)V",
       Args().j(c).h(glyphs.get()).h(positions.get()).i(0).i(0).i(1).j(font).j(paint));

  // Check that at least some pixels in the glyph bounds changed to red
  bool found_red = false;
  for (int y = 0; y < 32; ++y) {
    for (int x = 0; x < 32; ++x) {
      uint32_t px = uint32_t(call(rt, bmc, "nativeGetPixel", "(JII)I", Args().j(bitmap).i(x).i(y)));
      if ((px >> 16 & 0xFF) > 0x80 && (px & 0xFF) < 0x80) {
        found_red = true;
        break;
      }
    }
    if (found_red) break;
  }
  CHECK(found_red);

  // Out of bounds glyph offset throws IndexOutOfBoundsException
  CHECK_EQ(thrown(rt, [&] {
             call(rt, bc, "nDrawGlyphs", "(J[I[FIIIJJ)V",
                  Args().j(c).h(glyphs.get()).h(positions.get()).i(5).i(0).i(1).j(font).j(paint));
           }),
           std::string("java.lang.IndexOutOfBoundsException"));

  // Negative count returns without error
  call(rt, bc, "nDrawGlyphs", "(J[I[FIIIJJ)V",
       Args().j(c).h(glyphs.get()).h(positions.get()).i(0).i(0).i(0).j(font).j(paint));
}

TEST(graphics_text_run_shaper_and_positioned_glyphs) {
  Vm vm;
  rt::Runtime& rt = *vm.rt;

  const char* fb = "Landroid/graphics/fonts/Font$Builder;";
  const char* ffb = "Landroid/graphics/fonts/FontFamily$Builder;";
  const char* tf = "Landroid/graphics/Typeface;";
  const char* pt = "Landroid/graphics/Paint;";
  const char* trs = "Landroid/graphics/text/TextRunShaper;";
  const char* pg = "Landroid/graphics/text/PositionedGlyphs;";

  auto f32 = [](uint64_t v) {
    float f;
    uint32_t bits = uint32_t(v);
    std::memcpy(&f, &bits, 4);
    return f;
  };

  // Build a synthetic TrueType font with known glyph metrics
  test::TestFont font_spec;
  font_spec.glyphs = {
      {0, 500, 50, 0, 450, 700},
      {U'A', 550, 10, 0, 540, 700},
      {U'x', 500, 20, 0, 480, 480},
  };
  std::vector<uint8_t> ttf = font_spec.build();
  int32_t ttf_size = int32_t(ttf.size());
  int64_t data = bridge::native_wrap(rt, std::move(ttf), false);

  rt::GlobalRef buffer(rt, rt.alloc(rt.find_class("Ljava/nio/Buffer;")));
  rt::Object& b = rt.nonnull(buffer.get(), "b");
  rt::Field* address = b.klass->declared_field("address", "J");
  rt::Field* capacity = b.klass->declared_field("capacity", "I");
  b.fields.at(address->slot) = uint32_t(data);
  b.fields.at(address->slot + 1) = uint32_t(uint64_t(data) >> 32);
  b.fields.at(capacity->slot) = ttf_size;

  int64_t font_builder = int64_t(call(rt, fb, "nInitBuilder", "()J"));
  int64_t font = int64_t(call(rt, fb, "nBuild", "(JLjava/nio/ByteBuffer;Ljava/lang/String;Ljava/lang/String;IZI)J",
                              Args().j(font_builder).h(buffer.get()).h(rt.new_string_utf8("/system/fonts/Test.ttf"))
                                  .h(rt.new_string_utf8("en")).i(400).i(0).i(0)));

  int64_t family_builder = int64_t(call(rt, ffb, "nInitBuilder", "()J"));
  call(rt, ffb, "nAddFont", "(JJ)V", Args().j(family_builder).j(font));
  int64_t family = int64_t(call(rt, ffb, "nBuild", "(JLjava/lang/String;IZZI)J",
                                Args().j(family_builder).h(rt::kNull).i(0).i(0).i(0).i(0)));

  rt::GlobalRef families(rt, rt.new_array("[J", 1));
  std::memcpy(rt.array(families.get(), "j").data.data(), &family, 8);
  int64_t typeface = int64_t(call(rt, tf, "nativeCreateFromArray", "([JJII)J",
                                  Args().h(families.get()).j(0).i(400).i(0)));

  int64_t paint = int64_t(call(rt, pt, "nInit", "()J"));
  call(rt, pt, "nSetTypeface", "(JJ)V", Args().j(paint).j(typeface));
  call(rt, pt, "nSetTextSize", "(JF)V", Args().j(paint).f(10.0f));

  // Shape a String: "AxA"
  rt::Handle str = rt.new_string_utf8("AxA");
  int64_t layout_ptr = int64_t(call(rt, trs, "nativeShapeTextRun", "(Ljava/lang/String;IIIIZJ)J",
                                    Args().h(str).i(0).i(3).i(0).i(3).z(false).j(paint)));
  CHECK(layout_ptr != 0);

  // Check glyph count
  int32_t count = int32_t(call(rt, pg, "nGetGlyphCount", "(J)I", Args().j(layout_ptr)));
  CHECK_EQ(count, 3);

  // Check advance: 'A' advance 6.0 (hinted), 'x' advance 5.0 (hinted), total 17.0
  float total_advance = f32(call(rt, pg, "nGetTotalAdvance", "(J)F", Args().j(layout_ptr)));
  CHECK(std::fabs(total_advance - 17.0f) < 0.1f);

  // Check ascent/descent
  float ascent = f32(call(rt, pg, "nGetAscent", "(J)F", Args().j(layout_ptr)));
  float descent = f32(call(rt, pg, "nGetDescent", "(J)F", Args().j(layout_ptr)));
  CHECK(ascent < 0.0f);
  CHECK(descent >= 0.0f);

  // Check glyph IDs
  int32_t g0 = int32_t(call(rt, pg, "nGetGlyphId", "(JI)I", Args().j(layout_ptr).i(0)));
  int32_t g1 = int32_t(call(rt, pg, "nGetGlyphId", "(JI)I", Args().j(layout_ptr).i(1)));
  int32_t g2 = int32_t(call(rt, pg, "nGetGlyphId", "(JI)I", Args().j(layout_ptr).i(2)));
  CHECK_EQ(g0, 1);
  CHECK_EQ(g1, 2);
  CHECK_EQ(g2, 1);

  // Check positions
  float x0 = f32(call(rt, pg, "nGetX", "(JI)F", Args().j(layout_ptr).i(0)));
  float x1 = f32(call(rt, pg, "nGetX", "(JI)F", Args().j(layout_ptr).i(1)));
  float x2 = f32(call(rt, pg, "nGetX", "(JI)F", Args().j(layout_ptr).i(2)));
  float y0 = f32(call(rt, pg, "nGetY", "(JI)F", Args().j(layout_ptr).i(0)));
  CHECK(std::fabs(x0 - 0.0f) < 0.01f);
  CHECK(std::fabs(x1 - 6.0f) < 0.1f);
  CHECK(std::fabs(x2 - 11.0f) < 0.1f);
  CHECK(std::fabs(y0 - 0.0f) < 0.01f);

  // Check fakery and overrides
  CHECK(!bool(call(rt, pg, "nGetFakeBold", "(JI)Z", Args().j(layout_ptr).i(0))));
  CHECK(!bool(call(rt, pg, "nGetFakeItalic", "(JI)Z", Args().j(layout_ptr).i(0))));
  CHECK_EQ(f32(call(rt, pg, "nGetWeightOverride", "(JI)F", Args().j(layout_ptr).i(0))), -1.0f);
  CHECK_EQ(f32(call(rt, pg, "nGetItalicOverride", "(JI)F", Args().j(layout_ptr).i(0))), -1.0f);

  // Check font queries
  int32_t font_count = int32_t(call(rt, pg, "nGetFontCount", "(J)I", Args().j(layout_ptr)));
  CHECK_EQ(font_count, 1);
  int64_t font_ref = int64_t(call(rt, pg, "nGetFontRef", "(JI)J", Args().j(layout_ptr).i(0)));
  CHECK(font_ref != 0);
  CHECK_EQ(int32_t(call(rt, pg, "nGetFontId", "(JI)I", Args().j(layout_ptr).i(0))), 0);
  CHECK_EQ(int32_t(call(rt, pg, "nGetFontId", "(JI)I", Args().j(layout_ptr).i(1))), 0);
  CHECK_EQ(int32_t(call(rt, pg, "nGetFontId", "(JI)I", Args().j(layout_ptr).i(2))), 0);

  // Check nGetFont
  int64_t font_legacy = int64_t(call(rt, pg, "nGetFont", "(JI)J", Args().j(layout_ptr).i(0)));
  CHECK(font_legacy != 0);

  // Check release func
  int64_t release_func = int64_t(call(rt, pg, "nReleaseFunc", "()J"));
  CHECK(release_func != 0);

  // Test shaping with char[] and context slicing
  // full text: "xxAxAxx", context [1, 6) = "xAxAx", target [2, 5) = "AxA"
  std::u16string full_text = u"xxAxAxx";
  rt::GlobalRef char_arr(rt, rt.new_array("[C", uint32_t(full_text.size())));
  std::memcpy(rt.array(char_arr.get(), "c").data.data(), full_text.data(), full_text.size() * 2);

  int64_t sliced_ptr = int64_t(call(rt, trs, "nativeShapeTextRun", "([CIIIIZJ)J",
                                    Args().h(char_arr.get()).i(2).i(3).i(1).i(5).z(false).j(paint)));
  CHECK(sliced_ptr != 0);
  CHECK_EQ(int32_t(call(rt, pg, "nGetGlyphCount", "(J)I", Args().j(sliced_ptr))), 3);
  float sliced_adv = f32(call(rt, pg, "nGetTotalAdvance", "(J)F", Args().j(sliced_ptr)));
  CHECK(std::fabs(sliced_adv - 17.0f) < 0.1f);

  // Out-of-bounds error handling
  CHECK_EQ(thrown(rt, [&] {
             call(rt, trs, "nativeShapeTextRun", "(Ljava/lang/String;IIIIZJ)J",
                  Args().h(str).i(2).i(5).i(0).i(3).z(false).j(paint));
           }),
           std::string("java.lang.ArrayIndexOutOfBoundsException"));

  CHECK_EQ(thrown(rt, [&] {
             call(rt, trs, "nativeShapeTextRun", "(Ljava/lang/String;IIIIZJ)J",
                  Args().h(rt::kNull).i(0).i(1).i(0).i(1).z(false).j(paint));
           }),
           std::string("java.lang.NullPointerException"));

  CHECK_EQ(thrown(rt, [&] {
             call(rt, pg, "nGetGlyphId", "(JI)I", Args().j(layout_ptr).i(10));
           }),
           std::string("java.lang.ArrayIndexOutOfBoundsException"));

  CHECK_EQ(thrown(rt, [&] {
             call(rt, pg, "nGetFontRef", "(JI)J", Args().j(layout_ptr).i(5));
           }),
           std::string("java.lang.ArrayIndexOutOfBoundsException"));
}

TEST(surface_compositor_walks_the_layer_tree) {
  std::vector<tool::ClassDef> defs;
  defs.push_back(tool::assemble_smali(R"(
.class public Landroid/graphics/Canvas;
.super Ljava/lang/Object;
.field public mNativeCanvasWrapper:J
.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    return-void
.end method
)", "Canvas.smali"));

  defs.push_back(tool::assemble_smali(R"(
.class public Landroid/view/Surface;
.super Ljava/lang/Object;
.field public mNativeObject:J
.method public constructor <init>(J)V
    .registers 3
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    iput-wide p1, p0, Landroid/view/Surface;->mNativeObject:J
    return-void
.end method
)", "Surface.smali"));

  defs.push_back(tool::assemble_smali(R"(
.class public Landroid/graphics/Rect;
.super Ljava/lang/Object;
.field public left:I
.field public top:I
.field public right:I
.field public bottom:I
.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    return-void
.end method
)", "Rect.smali"));

  auto dex = dex::DexFile::open(tool::write_dex(defs), "test-surface.dex");
  rt::Runtime rt;
  rt.add_boot_dex(dex.get());
  bridge::NullHost host;
  bridge::install(rt.registry(), host);
  rt::Runtime::Scope scope(rt, "test");

  bridge::PostedFrame last_frame;
  int frame_count = 0;
  bridge::set_frame_listener([&](const bridge::PostedFrame& f) {
    last_frame = f;
    frame_count++;
  });

  const char* sc = "Landroid/view/SurfaceControl;";
  const char* bbq = "Landroid/graphics/BLASTBufferQueue;";
  const char* create_sig = "(Landroid/view/SurfaceSession;Ljava/lang/String;IIIIJLandroid/os/Parcel;)J";
  auto create = [&](const char* name, int32_t w, int32_t h, int32_t flags) {
    return int64_t(call(rt, sc, "nativeCreate", create_sig,
                        Args().h(rt::kNull).h(rt.new_string_utf8(name)).i(w).i(h).i(1).i(flags).j(0).h(rt::kNull)));
  };
  rt::Handle cv_obj = bridge::construct(rt, "Landroid/graphics/Canvas;", "()V", {});
  int64_t c_native = int64_t(call(rt, "Landroid/graphics/Canvas;", "nInitRaster", "(J)J", Args().j(0)));
  set_field_i64(rt, cv_obj, "mNativeCanvasWrapper", c_native);
  // A buffer queue on the layer, one frame of one color posted.
  auto post_color = [&](int64_t layer, int32_t w, int32_t h, uint32_t argb, int32_t format = 1) {
    int64_t q = int64_t(call(rt, bbq, "nativeCreate", "(Ljava/lang/String;Z)J",
                             Args().h(rt.new_string_utf8("bq")).z(false)));
    call(rt, bbq, "nativeUpdate", "(JJJJI)V", Args().j(q).j(layer).j(w).j(h).i(format));
    rt::Handle surface = rt::Handle(call(rt, bbq, "nativeGetSurface", "(JZ)Landroid/view/Surface;",
                                         Args().j(q).z(false)));
    int64_t s_ptr = get_field_i64(rt, surface, "mNativeObject");
    call(rt, "Landroid/view/Surface;", "nativeLockCanvas", "(JLandroid/graphics/Canvas;Landroid/graphics/Rect;)J",
         Args().j(s_ptr).h(cv_obj).h(rt::kNull));
    call(rt, "Landroid/graphics/BaseCanvas;", "nDrawColor", "(JII)V", Args().j(c_native).i(int32_t(argb)).i(3));
    call(rt, "Landroid/view/Surface;", "nativeUnlockCanvasAndPost", "(JLandroid/graphics/Canvas;)V",
         Args().j(s_ptr).h(cv_obj));
    return q;
  };
  auto apply = [&](const std::function<void(int64_t)>& changes) {
    int64_t t = int64_t(call(rt, sc, "nativeCreateTransaction", "()J"));
    changes(t);
    call(rt, sc, "nativeApplyTransaction", "(JZZ)V", Args().j(t).z(false).z(false));
  };
  auto pixel = [&](int x, int y) { return last_frame.pixels->at(size_t(y) * 1080 + size_t(x)); };
  auto red = [](uint32_t px) { return px & 0xFF; };
  auto blue = [](uint32_t px) { return (px >> 16) & 0xFF; };

  // A root layer covering the display: its buffer is the frame.
  int64_t base = create("base", 1080, 1920, 0);
  int64_t bq1 = post_color(base, 1080, 1920, 0xFF0000FF);
  CHECK_EQ(frame_count, 1);
  CHECK_EQ(last_frame.width, 1080);
  CHECK_EQ(last_frame.height, 1920);
  CHECK_EQ(last_frame.layer_name, std::string("base"));
  CHECK_EQ(blue(pixel(100, 100)), 255u);

  // A window as Android 17 makes it: the window manager's container layer at
  // the frame, the client's layer created out of the tree (NOT_ADD_TO_ROOT).
  constexpr int32_t kNotAddToRoot = 0x8000, kContainer = 0x80000, kEffect = 0x20000;
  int64_t window = create("Window", 0, 0, kContainer);
  apply([&](int64_t t) {
    call(rt, sc, "nativeSetPosition", "(JJFF)V", Args().j(t).j(window).f(100.0f).f(100.0f));
    call(rt, sc, "nativeSetLayer", "(JJI)V", Args().j(t).j(window).i(2));
  });
  CHECK_EQ(frame_count, 1);  // nothing drawn changed
  int64_t client = create("VRI-dialog", 0, 0, kNotAddToRoot);
  int64_t bq2 = post_color(client, 400, 300, 0xFFFF0000);
  CHECK_EQ(frame_count, 1);  // out of the tree: not shown
  apply([&](int64_t t) { call(rt, sc, "nativeReparent", "(JJJ)V", Args().j(t).j(client).j(window)); });
  CHECK_EQ(frame_count, 2);
  CHECK_EQ(last_frame.layer_name, std::string("composited"));
  CHECK_EQ(red(pixel(150, 150)), 255u);  // at the container's position
  CHECK_EQ(blue(pixel(150, 150)), 0u);
  CHECK_EQ(blue(pixel(50, 50)), 255u);
  CHECK_EQ(blue(pixel(510, 410)), 255u);  // past its 400 x 300

  // Dimmer: a black color layer of alpha 0.6 just below the window.
  int64_t dim = create("Dim Layer", 0, 0, kEffect);
  rt::GlobalRef black(rt, rt.new_array("[F", 3));
  apply([&](int64_t t) {
    call(rt, sc, "nativeSetColor", "(JJ[F)V", Args().j(t).j(dim).h(black.get()));
    call(rt, sc, "nativeSetRelativeLayer", "(JJJI)V", Args().j(t).j(dim).j(window).i(-1));
    call(rt, sc, "nativeSetAlpha", "(JJF)V", Args().j(t).j(dim).f(0.6f));
  });
  CHECK_EQ(frame_count, 3);
  CHECK_EQ(red(pixel(150, 150)), 255u);  // the window, above the dim
  uint32_t dimmed = blue(pixel(50, 50));  // 255 x 0.4
  CHECK(dimmed >= 100u && dimmed <= 104u);

  // Hiding the container hides the client under it; the dim stays.
  apply([&](int64_t t) { call(rt, sc, "nativeSetFlags", "(JJII)V", Args().j(t).j(window).i(1).i(1)); });
  CHECK_EQ(frame_count, 4);
  CHECK_EQ(red(pixel(150, 150)), 0u);
  dimmed = blue(pixel(150, 150));
  CHECK(dimmed >= 100u && dimmed <= 104u);

  // Transaction.remove: out of the tree; the base buffer alone again.
  apply([&](int64_t t) { call(rt, sc, "nativeReparent", "(JJJ)V", Args().j(t).j(dim).j(0)); });
  CHECK_EQ(frame_count, 5);
  CHECK_EQ(last_frame.layer_name, std::string("base"));
  CHECK_EQ(blue(pixel(50, 50)), 255u);

  // Matrices multiply down the tree (RequestedLayerState, LayerSnapshotBuilder): the container's
  // scales its client's position and buffer, as SurfaceView stretches one of a fixed size.
  auto is_red = [&](int x, int y) { return red(pixel(x, y)) == 255u && blue(pixel(x, y)) == 0u; };
  auto is_blue = [&](int x, int y) { return blue(pixel(x, y)) == 255u && red(pixel(x, y)) == 0u; };
  auto covers = [&](int left, int top, int right, int bottom) {  // red up to there, blue around
    const int x = (left + right) / 2, y = (top + bottom) / 2;
    return is_red(left + 2, top + 2) && is_red(right - 3, bottom - 3) && is_blue(left - 3, y) && is_blue(right + 2, y) &&
           is_blue(x, top - 3) && is_blue(x, bottom + 2);
  };
  auto set_matrix = [&](int64_t t, int64_t layer, float dsdx, float dtdx, float dtdy, float dsdy) {
    call(rt, sc, "nativeSetMatrix", "(JJFFFF)V", Args().j(t).j(layer).f(dsdx).f(dtdx).f(dtdy).f(dsdy));
  };
  apply([&](int64_t t) {
    call(rt, sc, "nativeSetFlags", "(JJII)V", Args().j(t).j(window).i(0).i(1));
    call(rt, sc, "nativeSetPosition", "(JJFF)V", Args().j(t).j(client).f(10.0f).f(20.0f));
    set_matrix(t, window, 1.5f, 0, 0, 0.5f);
  });
  CHECK(covers(115, 110, 715, 260));
  // A quarter turn clockwise about the container's position.
  apply([&](int64_t t) {
    call(rt, sc, "nativeSetPosition", "(JJFF)V", Args().j(t).j(window).f(500.0f).f(100.0f));
    set_matrix(t, window, 0, 1, -1, 0);
  });
  CHECK(covers(180, 110, 480, 510));
  // setScale takes the matrix's place; the client has its own as well.
  apply([&](int64_t t) {
    call(rt, sc, "nativeSetScale", "(JJFF)V", Args().j(t).j(window).f(0.5f).f(2.0f));
    set_matrix(t, client, 2, 0, 0, 0.5f);
  });
  CHECK(covers(505, 140, 905, 440));
  // The same for an opaque buffer, which has a way of its own; and one past the display's edges.
  apply([&](int64_t t) { call(rt, sc, "nativeReparent", "(JJJ)V", Args().j(t).j(client).j(0)); });
  int64_t video = create("video", 0, 0, kNotAddToRoot);
  int64_t bq3 = post_color(video, 96, 64, 0xFFFF0000, 4 /* RGB_565 */);
  apply([&](int64_t t) {
    call(rt, sc, "nativeReparent", "(JJJ)V", Args().j(t).j(video).j(window));
    call(rt, sc, "nativeSetPosition", "(JJFF)V", Args().j(t).j(window).f(20.0f).f(100.0f));
    set_matrix(t, window, 11.0f / 3, 0, 0, 5.5f);
  });
  CHECK(covers(20, 100, 372, 452));
  apply([&](int64_t t) {
    call(rt, sc, "nativeSetPosition", "(JJFF)V", Args().j(t).j(window).f(-100.0f).f(1800.0f));
    set_matrix(t, window, 5, 0, 0, 5);
  });
  CHECK(is_red(0, 1919) && is_red(377, 1803) && is_blue(383, 1900) && is_blue(100, 1797));
  // Nothing is left of a layer of no size.
  apply([&](int64_t t) { set_matrix(t, window, 0, 0, 0, 0); });
  CHECK(is_blue(0, 1919) && is_blue(377, 1803));

  // A layer that is given buffers (Transaction.setBuffer, ASurfaceTransaction_setBuffer) instead of a window's frames. The
  // picture: four squares of 8, white, red, green and black.
  constexpr uint32_t kWhite = 0xFFFFFFFF, kRed = 0xFF0000FF, kGreen = 0xFF00FF00, kBlack = 0xFF000000, kBlue = 0xFFFF0000;
  auto picture = [&](uint32_t format) {
    bridge::HardwareBuffer* made = nullptr;
    CHECK_EQ(bridge::allocate_buffer({16, 16, 1, format, 0x33, 0, 0, 0}, &made), 0);
    auto held = bridge::hold_buffer(made);
    bridge::release_buffer(made);
    std::vector<uint32_t> pixels(256);
    for (size_t i = 0; i < 256; ++i) pixels[i] = i / 16 < 8 ? (i % 16 < 8 ? kWhite : kRed) : (i % 16 < 8 ? kGreen : kBlack);
    CHECK(bridge::set_buffer_rgba(*held, pixels.data()));
    return held;
  };
  const int64_t holder = create("holder", 0, 0, 0x40000);
  auto pictures = bridge::create_buffer_layer("pictures", *bridge::layer_of_handle(holder));
  std::atomic<int> released{0};
  auto give = [&](const std::shared_ptr<bridge::HardwareBuffer>& buffer, const std::vector<bridge::LayerOp>& more) {
    auto t = bridge::new_transaction();
    auto given = std::make_shared<bridge::LayerBuffer>();
    given->buffer = buffer;
    given->released = [&] { ++released; };
    bridge::add_change(*t, {bridge::kSetBuffer, pictures->id, {}, given});
    for (auto op : more) op.layer = pictures->id, bridge::add_change(*t, std::move(op));
    bridge::apply_transaction(rt, *t);
  };
  auto bits = [](float f) { return std::bit_cast<uint32_t>(f); };
  auto shown = [&](std::initializer_list<std::tuple<int, int, uint32_t>> expected) {
    bool all = true;
    for (const auto& [x, y, color] : expected) {
      if (pixel(x, y) == color) continue;
      std::printf("  %d,%d : %08X au lieu de %08X\n", x, y, pixel(x, y), color);
      all = false;
    }
    return all;
  };
  const auto whole = picture(1);
  const int before = frame_count;
  give(whole, {{"nativeSetPosition", 0, {bits(300), bits(600)}}, {"nativeSetLayer", 0, {5}}});
  CHECK_EQ(frame_count, before + 1);  // the buffer and its place at once
  CHECK(shown({{300, 600, kWhite}, {315, 600, kRed}, {300, 615, kGreen}, {315, 615, kBlack}, {316, 615, kBlue}, {299, 600, kBlue}}));
  // A part of it, mirrored and turned, over a rectangle; the place above does not count any more.
  const std::vector<uint32_t> there{100, 600, 260, 680};
  give(whole, {{"nativeSetDestinationFrame", 0, there}});
  CHECK(shown({{102, 602, kWhite}, {257, 602, kRed}, {102, 677, kGreen}, {257, 677, kBlack}, {262, 602, kBlue}, {102, 682, kBlue}}));
  give(whole, {{"setBufferCrop", 0, {8, 0, 16, 16}}});
  CHECK(shown({{102, 602, kRed}, {257, 602, kRed}, {102, 677, kBlack}, {257, 677, kBlack}}));
  give(whole, {{"setBufferCrop", 0, {0, 0, 0, 0}}, {"nativeSetBufferTransform", 0, {4}}});  // ROT_90
  CHECK(shown({{102, 602, kGreen}, {257, 602, kWhite}, {102, 677, kBlack}, {257, 677, kRed}}));
  give(whole, {{"nativeSetBufferTransform", 0, {5}}});  // FLIP_H, then ROT_90
  CHECK(shown({{102, 602, kBlack}, {257, 602, kRed}, {102, 677, kGreen}, {257, 677, kWhite}}));
  give(whole, {{"nativeSetBufferTransform", 0, {7}}});  // ROT_270
  CHECK(shown({{102, 602, kRed}, {257, 602, kBlack}, {102, 677, kWhite}, {257, 677, kGreen}}));
  // The crop of a layer, in its space, is also that of those under it; the background fills what is left.
  const std::vector<uint32_t> nowhere{0, 0, 0, 0};
  give(whole, {{"nativeSetBufferTransform", 0, {0}}, {"nativeSetDestinationFrame", 0, nowhere}, {"nativeSetWindowCrop", 0, {4, 4, 12, 100}}});
  CHECK(shown({{303, 604, kBlue}, {304, 603, kBlue}, {304, 604, kWhite}, {311, 604, kRed}, {312, 604, kBlue}, {304, 615, kGreen},
               {304, 616, kBlue}}));
  apply([&](int64_t t) { call(rt, sc, "nativeSetWindowCrop", "(JJIIII)V", Args().j(t).j(holder).i(0).i(0).i(310).i(608)); });
  CHECK(shown({{304, 604, kWhite}, {309, 604, kRed}, {310, 604, kBlue}, {304, 607, kWhite}, {304, 608, kBlue}}));
  apply([&](int64_t t) {
    auto& changes = *bridge::transaction_of_handle(t);
    bridge::add_change(changes, {"setBackgroundColor", bridge::layer_of_handle(holder)->id, {0, bits(1), 0, bits(1)}});
  });
  CHECK(shown({{0, 0, kGreen}, {309, 607, kRed}, {303, 604, kGreen}, {309, 300, kGreen}, {310, 300, kBlue}, {300, 608, kBlue}}));
  // Another format, shown opaque whatever its alpha; then no buffer, then the layer gone.
  give(picture(4 /* RGB_565 */), {{"nativeSetWindowCrop", 0, nowhere}});
  CHECK(shown({{300, 600, kWhite}, {309, 600, kRed}, {310, 600, kBlue}}));
  // The colors of a space of its own are brought to the display's, sRGB: the values from the matrices of the two standards.
  bridge::HardwareBuffer* wide_colors = nullptr;
  CHECK_EQ(bridge::allocate_buffer({16, 16, 1, 1, 0x33, 0, 0, 0}, &wide_colors), 0);
  const auto p3 = bridge::hold_buffer(wide_colors);
  bridge::release_buffer(wide_colors);
  CHECK(bridge::set_buffer_rgba(*p3, std::vector<uint32_t>(256, 0xFF6464C8).data()));  // 200, 100, 100
  auto is_close = [&](uint32_t r, uint32_t g, uint32_t b) {
    const uint32_t c = pixel(305, 605);
    return std::abs(int(c & 0xFF) - int(r)) <= 1 && std::abs(int(c >> 8 & 0xFF) - int(g)) <= 1 && std::abs(int(c >> 16 & 0xFF) - int(b)) <= 1;
  };
  give(p3, {{"nativeSetDataSpace", 0, {0x08810000}}});  // ADATASPACE_SRGB
  CHECK(is_close(200, 100, 100));
  give(p3, {{"nativeSetDataSpace", 0, {0x088A0000}}});  // ADATASPACE_DISPLAY_P3
  CHECK(is_close(215, 93, 97));
  auto cleared = bridge::new_transaction();
  bridge::add_change(*cleared, {bridge::kNoBuffer, pictures->id, {}});
  bridge::apply_transaction(rt, *cleared);
  CHECK(shown({{300, 600, kGreen}, {309, 600, kGreen}}));
  // Each was given back once, in the end: on another thread, with the refresh that follows.
  for (int left = 2000; released < 10 && left; --left) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  CHECK_EQ(released.load(), 10);

  bridge::set_frame_listener(nullptr);
  call(rt, bbq, "nativeDestroy", "(J)V", Args().j(bq3));
  call(rt, bbq, "nativeDestroy", "(J)V", Args().j(bq1));
  call(rt, bbq, "nativeDestroy", "(J)V", Args().j(bq2));
}


