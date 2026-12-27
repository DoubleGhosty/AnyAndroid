// android.graphics.drawable.VectorDrawable natives (G3, ADR-006 J4), each
// signature checked against the framework.jar of Android 17, and
// com.android.internal.util.VirtualRefBasePtr, which owns the tree. HWUI's
// VectorDrawable tree as a property store: groups (rotation, pivot, scale,
// translation, children), full paths (stroke and fill, trimming, caps and
// joins, path data parsed as PathParser does) and clip paths, with HWUI's
// defaults and its property layouts (getFullPathProperties: the 48 bytes of
// FullPathProperties::PrimitiveFields; getGroupProperties: 7 floats).
// Drawing (nDraw) is Tree::draw and Tree::drawStaging of HWUI's
// VectorDrawable.cpp: the tree is drawn into a bitmap of the exact pixel size
// (at most 2048 a side), then that bitmap is drawn into the bounds with the
// root alpha and the colour filter. HWUI keeps the bitmap between draws and
// repaints it when a property changed; here it is repainted at every draw,
// which gives the same pixels.
//
// Also the natives of AnimatedVectorDrawable's VectorDrawableAnimatorRT
// (libs/hwui/jni/android_graphics_drawable_AnimatedVectorDrawable.cpp,
// PropertyValuesAnimatorSet, PropertyValuesHolder): the animator set, its
// property holders and their key frame data, as HWUI keeps them. Running the
// set (nStart, nReverse, nEnd, nReset) is RenderThread work on the RenderNode
// that last drew the drawable; AnyAndroid renders in software, where
// AnimatedVectorDrawable never records such a target and falls back on its
// UI thread animator (fallbackOntoUI): those four stay unbound.
#include "framework-bridge/internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "common/clock.h"
#include "common/text.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/skia_bridge.h"
#include "include/core/SkBitmap.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkPathMeasure.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;
using S = rt::ApiStatus;

enum class Kind { kGroup, kFullPath, kClipPath, kTree };

// FullPathProperties::PrimitiveFields, in its order and with its defaults.
struct PathFields {
  float stroke_width = 0;
  uint32_t stroke_color = 0;  // SK_ColorTRANSPARENT
  float stroke_alpha = 1;
  uint32_t fill_color = 0;
  float fill_alpha = 1;
  float trim_start = 0;
  float trim_end = 1;
  float trim_offset = 0;
  int32_t line_cap = 0;   // kButt_Cap
  int32_t line_join = 0;  // kMiter_Join
  float miter_limit = 4;
  int32_t fill_type = 0;  // winding
};
static_assert(sizeof(PathFields) == 48, "FullPathProperties::PrimitiveFields");

// GroupProperties::PrimitiveFields: rotate, pivotX, pivotY, scaleX, scaleY, translateX, translateY.
enum { kRotate, kPivotX, kPivotY, kScaleX, kScaleY, kTranslateX, kTranslateY, kGroupCount };

struct Node {
  Kind kind;
  int64_t handle = 0;
  std::string name;
  // Groups.
  std::array<float, kGroupCount> group{0, 0, 0, 1, 1, 0, 0};
  std::vector<std::shared_ptr<Node>> children;
  // Paths.
  SvgPathData data;
  PathFields fields;
  int64_t fill_gradient = 0, stroke_gradient = 0;
  // Trees.
  std::shared_ptr<Node> root;
  float viewport_width = 0, viewport_height = 0, root_alpha = 1;
  bool allow_caching = true, anti_alias = true;

  explicit Node(Kind k) : kind(k) {}
};

std::mutex& vd_lock() {
  static auto* m = new std::mutex;
  return *m;
}

// Kind tag: unique across the runtime (tests/check_handle_kinds.cmake).
HandleTable<Node>& nodes() {
  static auto* t = new HandleTable<Node>(0x1112);  // never destroyed
  return *t;
}

const char* kind_name(Kind k) {
  switch (k) {
    case Kind::kGroup: return "VGroup";
    case Kind::kFullPath: return "VFullPath";
    case Kind::kClipPath: return "VClipPath";
    default: return "VectorDrawable";
  }
}

std::shared_ptr<Node> node(Runtime& rt, int64_t h, std::initializer_list<Kind> kinds) {
  auto n = nodes().get(h);
  bool ok = false;
  if (n) {
    for (Kind k : kinds) ok = ok || n->kind == k;
  }
  if (!ok) {
    rt.throw_new("Ljava/lang/IllegalStateException;",
                 std::string("[AnyAndroid] ") + kind_name(*kinds.begin()) + " invalide");
  }
  return n;
}

int64_t add(std::shared_ptr<Node> n) {
  int64_t h = nodes().add(n);
  n->handle = h;
  return h;
}

// Deleting a tree deletes its root group and, through it, every descendant.
void forget(const std::shared_ptr<Node>& n) {
  if (!n) return;
  for (const auto& child : n->children) forget(child);
  forget(n->root);
  nodes().remove(n->handle);
}

// VirtualRefBasePtr: HWUI's VirtualLightRefBase counts, starting at 0.
std::map<int64_t, int32_t>& strong_counts() {
  static auto* m = new std::map<int64_t, int32_t>;
  return *m;
}

std::string string_arg(Runtime& rt, Handle h) {
  if (h == kNull) rt.throw_npe("VectorDrawable : chaîne null");
  return text::utf16_to_utf8(rt.string_value(h));
}

// Binds a float getter and setter of a group property.
void group_property(rt::NativeRegistry& r, const char* vd, const char* get, const char* set, int index) {
  r.bind(vd, get, "(J)F", [index](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    return rt::ret_float(node(rt, a.i64(0), {Kind::kGroup})->group[size_t(index)]);
  });
  r.bind(vd, set, "(JF)V", [index](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    node(rt, a.i64(0), {Kind::kGroup})->group[size_t(index)] = a.f32(2);
    return 0;
  });
}

// The same for a full path property (float or color).
template <typename T>
void path_property(rt::NativeRegistry& r, const char* vd, const char* get, const char* set, T PathFields::*field) {
  constexpr bool is_float = std::is_same_v<T, float>;
  r.bind(vd, get, is_float ? "(J)F" : "(J)I", [field](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    T v = node(rt, a.i64(0), {Kind::kFullPath})->fields.*field;
    if constexpr (is_float) {
      return rt::ret_float(v);
    } else {
      return rt::ret_int(int32_t(v));
    }
  });
  r.bind(vd, set, is_float ? "(JF)V" : "(JI)V", [field](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    if constexpr (is_float) {
      node(rt, a.i64(0), {Kind::kFullPath})->fields.*field = a.f32(2);
    } else {
      node(rt, a.i64(0), {Kind::kFullPath})->fields.*field = T(a.i32(2));
    }
    return 0;
  });
}

// --- Drawing (VectorDrawable.cpp of HWUI) ---------------------------------

// applyTrim: the part [start, end) of the path's length, offset, wrapping around.
SkPath apply_trim(const SkPath& in, float trim_start, float trim_end, float trim_offset) {
  if (trim_start == 0.0f && trim_end == 1.0f) return in;
  if (trim_start == trim_end) return SkPath();
  SkPathMeasure measure(in, false);
  float len = SkScalarToFloat(measure.getLength());
  float start = len * std::fmod(trim_start + trim_offset, 1.0f);
  float end = len * std::fmod(trim_end + trim_offset, 1.0f);
  SkPathBuilder builder;
  if (start > end) {
    measure.getSegment(start, len, &builder, true);
    if (end > 0) measure.getSegment(0, end, &builder, true);
  } else {
    measure.getSegment(start, end, &builder, true);
  }
  return builder.detach();
}

SkColor apply_alpha(uint32_t color, float alpha) {
  int alpha_byte = int(SkColorGetA(color));
  return SkColorSetA(color, U8CPU(alpha_byte * alpha));
}

// Node::draw for a group, a full path or a clip path. Called with vd_lock held.
void draw_node(Runtime& rt, SkCanvas* out, const Node& n, bool anti_alias) {
  if (n.kind == Kind::kGroup) {
    SkAutoCanvasRestore saver(out, true);
    // Group::getLocalMatrix.
    const auto& g = n.group;
    SkMatrix m;
    m.postTranslate(-g[kPivotX], -g[kPivotY]);
    m.postScale(g[kScaleX], g[kScaleY]);
    m.postRotate(g[kRotate], 0, 0);
    m.postTranslate(g[kTranslateX] + g[kPivotX], g[kTranslateY] + g[kPivotY]);
    out->concat(m);
    for (const auto& child : n.children) draw_node(rt, out, *child, anti_alias);
    return;
  }
  SkPath path = skia_path_of(svg_path_snapshot(n.data));
  if (n.kind == Kind::kClipPath) {
    out->clipPath(path, true);
    return;
  }
  // FullPath::getUpdatedPath then FullPath::draw.
  const PathFields& p = n.fields;
  path = apply_trim(path, p.trim_start, p.trim_end, p.trim_offset);
  sk_sp<SkShader> fill = skia_shader(rt, n.fill_gradient);
  sk_sp<SkShader> stroke = skia_shader(rt, n.stroke_gradient);
  if (fill || p.fill_color != SK_ColorTRANSPARENT) path.setFillType(static_cast<SkPathFillType>(p.fill_type));
  SkPaint paint;
  bool needs_fill = false;
  if (fill) {
    paint.setColor(apply_alpha(SK_ColorBLACK, p.fill_alpha));
    paint.setShader(fill);
    needs_fill = true;
  } else if (p.fill_color != SK_ColorTRANSPARENT) {
    paint.setColor(apply_alpha(p.fill_color, p.fill_alpha));
    needs_fill = true;
  }
  if (needs_fill) {
    paint.setStyle(SkPaint::kFill_Style);
    paint.setAntiAlias(anti_alias);
    out->drawPath(path, paint);
  }
  bool needs_stroke = false;
  if (stroke) {
    paint.setColor(apply_alpha(SK_ColorBLACK, p.stroke_alpha));
    paint.setShader(stroke);
    needs_stroke = true;
  } else if (p.stroke_color != SK_ColorTRANSPARENT) {
    paint.setColor(apply_alpha(p.stroke_color, p.stroke_alpha));
    needs_stroke = true;
  }
  if (needs_stroke) {
    paint.setStyle(SkPaint::kStroke_Style);
    paint.setAntiAlias(anti_alias);
    paint.setStrokeJoin(SkPaint::Join(p.line_join));
    paint.setStrokeCap(SkPaint::Cap(p.line_cap));
    paint.setStrokeMiter(p.miter_limit);
    paint.setStrokeWidth(p.stroke_width);
    out->drawPath(path, paint);
  }
}

// PropertyValuesHolder subclasses of HWUI, one struct with a type.
struct Holder {
  enum Type { kGroup, kPathColor, kPath, kPathData, kRootAlpha };
  Type type;
  std::shared_ptr<Node> target;  // group, path or tree animated
  int32_t property_id = 0;
  float float_start = 0, float_end = 0;     // group, path, root alpha
  int32_t color_start = 0, color_end = 0;   // path color (SkColor)
  SvgPathData path_start, path_end;         // path data (copied, as HWUI)
  std::vector<float> float_data;            // setPropertyDataSource
  std::vector<int32_t> int_data;
  int64_t handle = 0;

  explicit Holder(Type t) : type(t) {}
  bool holds_floats() const { return type == kGroup || type == kPath || type == kRootAlpha; }
};

// PropertyAnimator: one holder, owned, with its interpolator (owned too) and timing.
struct PropertyAnimator {
  std::shared_ptr<Holder> holder;
  int64_t interpolator = 0;
  int64_t start_delay = 0, duration = 0;
  uint32_t repeat_count = 0;  // UINT32_MAX for -1 (infinite)
  int32_t repeat_mode = 0;
  int64_t total_duration = 0;
};

// PropertyValuesAnimatorSet, a VirtualLightRefBase held by VirtualRefBasePtr.
struct AnimatorSet {
  std::vector<PropertyAnimator> animators;
  std::shared_ptr<Node> tree;  // sp<VectorDrawableRoot>: one strong reference on the tree
  bool infinite = false;
  int32_t strong = 0;
  int64_t handle = 0;
};

// Kind tags: unique across the runtime (tests/check_handle_kinds.cmake).
HandleTable<AnimatorSet>& animator_sets() {
  static auto* t = new HandleTable<AnimatorSet>(0x112E);  // never destroyed
  return *t;
}

HandleTable<Holder>& holders() {
  static auto* t = new HandleTable<Holder>(0x112F);  // never destroyed
  return *t;
}

constexpr int64_t kAnimatorSetKind = 0x112E;

// CanvasProperty (android_graphics_CanvasProperty.cpp): HWUI's CanvasPropertyPrimitive (a float)
// and CanvasPropertyPaint, VirtualLightRefBase objects held by VirtualRefBasePtr. Only a
// hardware canvas animates them (RenderNodeAnimator); RippleDrawable makes them on every
// hotspot change even with a software canvas, where they are kept and never read.
struct CanvasPropertyValue {
  float value = 0;
  int64_t paint = 0;  // the Paint's native handle at creation (HWUI copies the SkPaint)
  int32_t strong = 0;
};
constexpr int64_t kCanvasPropertyKind = 0x1137;
HandleTable<CanvasPropertyValue>& canvas_properties() {
  static auto* t = new HandleTable<CanvasPropertyValue>(0x1137);  // never destroyed
  return *t;
}

// HardwareRendererObserver (android_graphics_HardwareRendererObserver.cpp): HWUI's frame metrics
// observer, a VirtualLightRefBase held by VirtualRefBasePtr. HWUI's render thread fills its
// queue once per frame it draws; with software drawing (ADR-006) no frame goes through HWUI, so
// the queue stays empty and getNextBuffer always answers -1 (no data), as for an observer of a
// renderer that draws nothing.
struct FrameObserver {
  bool wait_for_present_time = false;
  int32_t strong = 0;
};
constexpr int64_t kFrameObserverKind = 0x1138;
HandleTable<FrameObserver>& frame_observers() {
  static auto* t = new HandleTable<FrameObserver>(0x1138);  // never destroyed
  return *t;
}

// RenderNodeAnimator (android_graphics_animation_RenderNodeAnimator.cpp): HWUI's animators of a
// RenderNode's properties, of a canvas property or of the clip of a circular reveal, which its
// render thread plays. With software drawing (ADR-006) no RenderNode is drawn: the animation shows
// nothing, but it lasts what it should and its end is told to Java, whose listeners put the
// application in its final state (a view hidden by a circular reveal, for instance).
struct RenderAnimator {
  int64_t duration = 300, start_delay = 0, interpolator = 0;
  float start_value = 0;
  bool started = false;
  int32_t strong = 0;
  rt::GlobalRef listener;  // the Java animator, until its end (AnimationListenerBridge)
  ~RenderAnimator() {
    if (interpolator != 0) ui_interpolator_release(interpolator);
  }
};
constexpr int64_t kRenderAnimatorKind = 0x1148;
HandleTable<RenderAnimator>& render_animators() {
  static auto* t = new HandleTable<RenderAnimator>(0x1148);  // never destroyed
  return *t;
}

std::shared_ptr<RenderAnimator> render_animator(Runtime& rt, int64_t h) {
  auto anim = render_animators().get(h);
  if (!anim) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] RenderNodeAnimator invalide");
  return anim;
}

// AnimationListenerBridge::onAnimationFinished, once: Java posts onFinished to its Handler.
void finish_render_animator(Runtime& rt, const std::shared_ptr<RenderAnimator>& anim) {
  rt::GlobalRef listener = anim->listener;
  if (listener.get() == kNull) return;
  anim->listener = rt::GlobalRef();
  rt.call_static("Landroid/graphics/animation/RenderNodeAnimator;", "callOnFinished",
                 "(Landroid/graphics/animation/RenderNodeAnimator;)V", {listener.get()});
}

void register_render_node_animator(rt::NativeRegistry& r) {
  const char* rna = "Landroid/graphics/animation/RenderNodeAnimator;";
  const char* note = "sans effet visible (dessin logiciel) : durée et fin seulement";
  constexpr auto kPartial = rt::ApiStatus::kPartial;
  auto create = [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_long(render_animators().add(std::make_shared<RenderAnimator>()));
  };
  r.bind(rna, "nCreateAnimator", "(IF)J", create, kPartial, note);
  r.bind(rna, "nCreateCanvasPropertyFloatAnimator", "(JF)J", create, kPartial, note);
  r.bind(rna, "nCreateCanvasPropertyPaintAnimator", "(JIF)J", create, kPartial, note);
  r.bind(rna, "nCreateRevealAnimator", "(IIFF)J", create, kPartial, note);
  r.bind(rna, "nSetStartValue", "(JF)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    render_animator(rt, a.i64(0))->start_value = a.f32(2);
    return 0;
  });
  r.bind(rna, "nSetDuration", "(JJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    render_animator(rt, a.i64(0))->duration = std::max<int64_t>(a.i64(2), 0);
    return 0;
  });
  r.bind(rna, "nGetDuration", "(J)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_long(render_animator(rt, a.i64(0))->duration);
  });
  r.bind(rna, "nSetStartDelay", "(JJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    render_animator(rt, a.i64(0))->start_delay = std::max<int64_t>(a.i64(2), 0);
    return 0;
  });
  // The animator owns its interpolator.
  r.bind(rna, "nSetInterpolator", "(JJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto anim = render_animator(rt, a.i64(0));
    if (anim->interpolator != 0) ui_interpolator_release(anim->interpolator);
    anim->interpolator = a.i64(2);
    return 0;
  });
  r.bind(rna, "nSetAllowRunningAsync", "(JZ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    render_animator(rt, a.i64(0));
    return 0;
  });
  r.bind(rna, "nSetListener", "(JLandroid/graphics/animation/RenderNodeAnimator;)V",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           render_animator(rt, a.i64(0))->listener = rt::GlobalRef(rt, a.h(2));
           return 0;
         });
  r.bind(rna, "nStart", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto anim = render_animator(rt, a.i64(0));
    if (std::exchange(anim->started, true)) return 0;
    int64_t queue = current_message_queue();
    // Longer than 292 years: never.
    constexpr int64_t kMaxMillis = INT64_MAX / 4 / 1'000'000;
    int64_t length = std::min(anim->start_delay, kMaxMillis) + std::min(anim->duration, kMaxMillis);
    if (queue == 0) {
      finish_render_animator(rt, anim);
    } else {
      post_queue_callback(rt, queue, clock::monotonic_nanos() + length * 1'000'000,
                          [anim](Runtime& rt2) { finish_render_animator(rt2, anim); });
    }
    return 0;
  });
  // BaseRenderNodeAnimator::cancel: the end comes at once.
  r.bind(rna, "nEnd", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    finish_render_animator(rt, render_animator(rt, a.i64(0)));
    return 0;
  });
}

std::shared_ptr<AnimatorSet> animator_set(Runtime& rt, int64_t h) {
  auto set = animator_sets().get(h);
  if (!set) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] PropertyValuesAnimatorSet invalide");
  return set;
}

std::shared_ptr<Holder> holder(Runtime& rt, int64_t h) {
  auto hd = holders().get(h);
  if (!hd) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] PropertyValuesHolder invalide");
  return hd;
}

int64_t add_holder(std::shared_ptr<Holder> hd) {
  int64_t h = holders().add(hd);
  hd->handle = h;
  return h;
}

// A strong reference on a tree dropped: the tree goes with the last one.
void release_tree_locked(const std::shared_ptr<Node>& tree) {
  if (!tree) return;
  auto it = strong_counts().find(tree->handle);
  if (it == strong_counts().end() || --it->second <= 0) {
    if (it != strong_counts().end()) strong_counts().erase(it);
    forget(tree);
  }
}

// ~PropertyValuesAnimatorSet: its animators, their holders and interpolators, its tree reference.
void destroy_set_locked(const std::shared_ptr<AnimatorSet>& set) {
  for (const auto& anim : set->animators) {
    holders().remove(anim.holder->handle);
    if (anim.interpolator != 0) ui_interpolator_release(anim.interpolator);
  }
  set->animators.clear();
  release_tree_locked(set->tree);
  set->tree.reset();
  animator_sets().remove(set->handle);
}

}  // namespace

bool canvas_property_float(int64_t handle, float& out) {
  auto p = canvas_properties().get(handle);
  if (!p || p->paint) return false;
  out = p->value;
  return true;
}

int64_t canvas_property_paint(int64_t handle) {
  auto p = canvas_properties().get(handle);
  return p ? p->paint : 0;
}

void register_framework_vector_drawable(rt::NativeRegistry& r) {
  register_render_node_animator(r);
  const char* ref = "Lcom/android/internal/util/VirtualRefBasePtr;";
  r.bind("Landroid/graphics/CanvasProperty;", "nCreateFloat", "(F)J", [](Runtime&, NativeArgs& a) -> uint64_t {
    auto p = std::make_shared<CanvasPropertyValue>();
    p->value = a.f32(0);
    return rt::ret_long(canvas_properties().add(p));
  });
  r.bind("Landroid/graphics/CanvasProperty;", "nCreatePaint", "(J)J", [](Runtime&, NativeArgs& a) -> uint64_t {
    auto p = std::make_shared<CanvasPropertyValue>();
    p->paint = a.i64(0);
    return rt::ret_long(canvas_properties().add(p));
  });
  const char* observer = "Landroid/graphics/HardwareRendererObserver;";
  r.bind(observer, "nCreateObserver", "(Ljava/lang/ref/WeakReference;Z)J", [](Runtime&, NativeArgs& a) -> uint64_t {
    auto o = std::make_shared<FrameObserver>();
    o->wait_for_present_time = a.i32(1) != 0;
    std::lock_guard<std::mutex> guard(vd_lock());
    return rt::ret_long(frame_observers().add(o));
  });
  r.bind(observer, "nGetNextBuffer", "(J[J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    if (!frame_observers().get(a.i64(0))) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] HardwareRendererObserver invalide");
    if (a.h(2) == kNull) rt.throw_npe("HardwareRendererObserver : tableau null");
    return rt::ret_int(-1);
  });
  // View.addFrameMetricsListener on a window shown without a ThreadedRenderer: Android only logs
  // that it cannot observe the frames, then removeFrameMetricsListener throws, as the listener was
  // never added. On a phone every window has a renderer and applications count on it (the Play
  // Store crashes): the listener is registered here as in a window with a renderer, whose observer
  // never hears of a frame. The other cases run the original method.
  r.intrinsic("Landroid/view/View;", "addFrameMetricsListener",
              "(Landroid/view/Window;Landroid/view/Window$OnFrameMetricsAvailableListener;Landroid/os/Handler;)V",
              [](Runtime& rt, NativeArgs& a) -> uint64_t {
                auto field = [&rt](Handle h, const char* name, const char* type) -> uint32_t& {
                  rt::Object& o = rt.nonnull(h, name);
                  rt::Field* f = find_field(o.klass, name, type);
                  if (!f || f->is_static()) rt.throw_new("Ljava/lang/NoSuchFieldError;", name);
                  return o.fields.at(f->slot);
                };
                Handle attach_info = field(a.h(0), "mAttachInfo", "Landroid/view/View$AttachInfo;");
                if (attach_info == kNull || field(attach_info, "mThreadedRenderer", "Landroid/view/ThreadedRenderer;") != kNull) {
                  const rt::Frame& f = rt.current_thread()->frames.back();
                  return rt.invoke_bytecode(f.method, f.regs, f.nregs);
                }
                Handle added = construct(rt, "Landroid/view/FrameMetricsObserver;",
                                            "(Landroid/view/Window;Landroid/os/Handler;Landroid/view/Window$OnFrameMetricsAvailableListener;)V",
                                            {a.h(1), a.h(3), a.h(2)});
                constexpr const char* kObservers = "mFrameMetricsObservers";
                if (field(a.h(0), kObservers, "Ljava/util/ArrayList;") == kNull) {
                  Handle list = construct(rt, "Ljava/util/ArrayList;", "()V", {});
                  field(a.h(0), kObservers, "Ljava/util/ArrayList;") = list;
                }
                rt.call_virtual(field(a.h(0), kObservers, "Ljava/util/ArrayList;"), "add", "(Ljava/lang/Object;)Z", {added});
                return 0;
              }, "fenêtre sans ThreadedRenderer : écouteur inscrit, sans image à signaler");
  // The VirtualLightRefBase objects handed out: VectorDrawable trees,
  // AnimatedVectorDrawable's animator sets, canvas properties, frame observers.
  r.bind(ref, "nIncStrong", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    if ((a.i64(0) >> 48) == kFrameObserverKind) {
      auto o = frame_observers().get(a.i64(0));
      if (!o) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] HardwareRendererObserver invalide");
      ++o->strong;
      return 0;
    }
    if ((a.i64(0) >> 48) == kCanvasPropertyKind) {
      auto p = canvas_properties().get(a.i64(0));
      if (!p) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] CanvasProperty invalide");
      ++p->strong;
      return 0;
    }
    if ((a.i64(0) >> 48) == kRenderAnimatorKind) {
      ++render_animator(rt, a.i64(0))->strong;
      return 0;
    }
    if ((a.i64(0) >> 48) == kAnimatorSetKind) {
      ++animator_set(rt, a.i64(0))->strong;
      return 0;
    }
    node(rt, a.i64(0), {Kind::kTree});
    ++strong_counts()[a.i64(0)];
    return 0;
  });
  r.bind(ref, "nDecStrong", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    if ((a.i64(0) >> 48) == kFrameObserverKind) {
      auto o = frame_observers().get(a.i64(0));
      if (!o) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] HardwareRendererObserver invalide");
      if (--o->strong <= 0) frame_observers().remove(a.i64(0));
      return 0;
    }
    if ((a.i64(0) >> 48) == kCanvasPropertyKind) {
      auto p = canvas_properties().get(a.i64(0));
      if (!p) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] CanvasProperty invalide");
      if (--p->strong <= 0) canvas_properties().remove(a.i64(0));
      return 0;
    }
    if ((a.i64(0) >> 48) == kRenderAnimatorKind) {
      auto anim = render_animator(rt, a.i64(0));
      if (--anim->strong <= 0) render_animators().remove(a.i64(0));
      return 0;
    }
    if ((a.i64(0) >> 48) == kAnimatorSetKind) {
      auto set = animator_set(rt, a.i64(0));
      if (--set->strong <= 0) destroy_set_locked(set);
      return 0;
    }
    auto tree = node(rt, a.i64(0), {Kind::kTree});
    auto it = strong_counts().find(a.i64(0));
    if (it == strong_counts().end() || --it->second <= 0) {
      if (it != strong_counts().end()) strong_counts().erase(it);
      forget(tree);
    }
    return 0;
  });

  const char* vd = "Landroid/graphics/drawable/VectorDrawable;";
  // Nodes and trees. Copies take the properties, path data and name, not the
  // children (Java adds them again).
  r.bind(vd, "nCreateGroup", "()J", [](Runtime&, NativeArgs&) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    return rt::ret_long(add(std::make_shared<Node>(Kind::kGroup)));
  });
  r.bind(vd, "nCreateFullPath", "()J", [](Runtime&, NativeArgs&) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    return rt::ret_long(add(std::make_shared<Node>(Kind::kFullPath)));
  });
  r.bind(vd, "nCreateClipPath", "()J", [](Runtime&, NativeArgs&) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    return rt::ret_long(add(std::make_shared<Node>(Kind::kClipPath)));
  });
  const std::pair<const char*, Kind> copies[] = {
      {"nCreateGroup", Kind::kGroup}, {"nCreateFullPath", Kind::kFullPath}, {"nCreateClipPath", Kind::kClipPath}};
  for (const auto& [name, kind] : copies) {
    r.bind(vd, name, "(J)J", [kind = kind](Runtime& rt, NativeArgs& a) -> uint64_t {
      std::lock_guard<std::mutex> guard(vd_lock());
      auto src = node(rt, a.i64(0), {kind});
      auto copy = std::make_shared<Node>(kind);
      copy->name = src->name;
      copy->group = src->group;
      copy->data = src->data;
      copy->fields = src->fields;
      copy->fill_gradient = src->fill_gradient;
      copy->stroke_gradient = src->stroke_gradient;
      return rt::ret_long(add(std::move(copy)));
    });
  }
  r.bind(vd, "nCreateTree", "(J)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    auto tree = std::make_shared<Node>(Kind::kTree);
    tree->root = node(rt, a.i64(0), {Kind::kGroup});
    return rt::ret_long(add(std::move(tree)));
  });
  r.bind(vd, "nCreateTreeFromCopy", "(JJ)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    auto src = node(rt, a.i64(0), {Kind::kTree});
    auto tree = std::make_shared<Node>(Kind::kTree);
    tree->root = node(rt, a.i64(2), {Kind::kGroup});
    tree->viewport_width = src->viewport_width;
    tree->viewport_height = src->viewport_height;
    tree->root_alpha = src->root_alpha;
    return rt::ret_long(add(std::move(tree)));
  });
  r.bind(vd, "nSetName", "(JLjava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::string name = string_arg(rt, a.h(2));
    std::lock_guard<std::mutex> guard(vd_lock());
    node(rt, a.i64(0), {Kind::kGroup, Kind::kFullPath, Kind::kClipPath})->name = std::move(name);
    return 0;
  });
  r.bind(vd, "nAddChild", "(JJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    auto group = node(rt, a.i64(0), {Kind::kGroup});
    auto child = node(rt, a.i64(2), {Kind::kGroup, Kind::kFullPath, Kind::kClipPath});
    group->children.push_back(std::move(child));
    return 0;
  });

  // Trees.
  r.bind(vd, "nSetAllowCaching", "(JZ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    node(rt, a.i64(0), {Kind::kTree})->allow_caching = a.i32(2) != 0;
    return 0;
  });
  r.bind(vd, "nSetAntiAlias", "(JZ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    node(rt, a.i64(0), {Kind::kTree})->anti_alias = a.i32(2) != 0;
    return 0;
  });
  r.bind(vd, "nSetRendererViewportSize", "(JFF)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    auto tree = node(rt, a.i64(0), {Kind::kTree});
    tree->viewport_width = a.f32(2);
    tree->viewport_height = a.f32(3);
    return 0;
  });
  r.bind(vd, "nSetRootAlpha", "(JF)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    auto tree = node(rt, a.i64(0), {Kind::kTree});
    float alpha = a.f32(2);
    if (alpha == tree->root_alpha) return rt::ret_bool(false);
    tree->root_alpha = alpha;
    return rt::ret_bool(true);
  });
  r.bind(vd, "nGetRootAlpha", "(J)F", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    return rt::ret_float(node(rt, a.i64(0), {Kind::kTree})->root_alpha);
  });

  // Groups.
  r.bind(vd, "nUpdateGroupProperties", "(JFFFFFFF)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    auto group = node(rt, a.i64(0), {Kind::kGroup});
    for (int i = 0; i < kGroupCount; ++i) group->group[size_t(i)] = a.f32(uint32_t(2 + i));
    return 0;
  });
  r.bind(vd, "nGetGroupProperties", "(J[FI)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::array<float, kGroupCount> values;
    {
      std::lock_guard<std::mutex> guard(vd_lock());
      values = node(rt, a.i64(0), {Kind::kGroup})->group;
    }
    if (a.i32(3) != kGroupCount) {
      rt.throw_new("Ljava/lang/IllegalArgumentException;", "[AnyAndroid] propriétés de groupe : 7 attendues");
    }
    rt::ArrayObject& out = rt.array(a.h(2), "float[]");
    if (out.length < kGroupCount) rt.throw_new("Ljava/lang/ArrayIndexOutOfBoundsException;");
    std::memcpy(out.data.data(), values.data(), sizeof values);
    return rt::ret_bool(true);
  });
  group_property(r, vd, "nGetRotation", "nSetRotation", kRotate);
  group_property(r, vd, "nGetPivotX", "nSetPivotX", kPivotX);
  group_property(r, vd, "nGetPivotY", "nSetPivotY", kPivotY);
  group_property(r, vd, "nGetScaleX", "nSetScaleX", kScaleX);
  group_property(r, vd, "nGetScaleY", "nSetScaleY", kScaleY);
  group_property(r, vd, "nGetTranslateX", "nSetTranslateX", kTranslateX);
  group_property(r, vd, "nGetTranslateY", "nSetTranslateY", kTranslateY);

  // Paths.
  r.bind(vd, "nSetPathString", "(JLjava/lang/String;I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::string s = string_arg(rt, a.h(2));
    SvgPathData data;
    std::string error;
    bool ok = parse_svg_path(s, size_t(std::max(a.i32(3), 0)), data, error);
    if (!ok) rt.throw_new("Ljava/lang/IllegalArgumentException;", error);
    std::lock_guard<std::mutex> guard(vd_lock());
    node(rt, a.i64(0), {Kind::kFullPath, Kind::kClipPath})->data = std::move(data);
    return 0;
  });
  r.bind(vd, "nSetPathData", "(JJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    SvgPathData data = svg_path_data(rt, a.i64(2));
    std::lock_guard<std::mutex> guard(vd_lock());
    node(rt, a.i64(0), {Kind::kFullPath, Kind::kClipPath})->data = std::move(data);
    return 0;
  });
  r.bind(vd, "nUpdateFullPathProperties", "(JFIFIFFFFFIII)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    PathFields& f = node(rt, a.i64(0), {Kind::kFullPath})->fields;
    f.stroke_width = a.f32(2);
    f.stroke_color = uint32_t(a.i32(3));
    f.stroke_alpha = a.f32(4);
    f.fill_color = uint32_t(a.i32(5));
    f.fill_alpha = a.f32(6);
    f.trim_start = a.f32(7);
    f.trim_end = a.f32(8);
    f.trim_offset = a.f32(9);
    f.miter_limit = a.f32(10);
    f.line_cap = a.i32(11);
    f.line_join = a.i32(12);
    f.fill_type = a.i32(13);
    return 0;
  });
  r.bind(vd, "nGetFullPathProperties", "(J[BI)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    PathFields fields;
    {
      std::lock_guard<std::mutex> guard(vd_lock());
      fields = node(rt, a.i64(0), {Kind::kFullPath})->fields;
    }
    if (a.i32(3) != int32_t(sizeof fields)) {
      rt.throw_new("Ljava/lang/IllegalArgumentException;", "[AnyAndroid] propriétés de chemin : 48 octets attendus");
    }
    rt::ArrayObject& out = rt.array(a.h(2), "byte[]");
    if (out.length < int32_t(sizeof fields)) rt.throw_new("Ljava/lang/ArrayIndexOutOfBoundsException;");
    std::memcpy(out.data.data(), &fields, sizeof fields);
    return rt::ret_bool(true);
  });
  for (const char* name : {"nUpdateFullPathFillGradient", "nUpdateFullPathStrokeGradient"}) {
    bool fill = std::strcmp(name, "nUpdateFullPathFillGradient") == 0;
    r.bind(vd, name, "(JJ)V", [fill](Runtime& rt, NativeArgs& a) -> uint64_t {
      std::lock_guard<std::mutex> guard(vd_lock());
      auto path = node(rt, a.i64(0), {Kind::kFullPath});
      (fill ? path->fill_gradient : path->stroke_gradient) = a.i64(2);
      return 0;
    }, S::kPartial, "dégradé retenu, appliqué au rendu (J7)");
  }
  path_property(r, vd, "nGetStrokeWidth", "nSetStrokeWidth", &PathFields::stroke_width);
  path_property(r, vd, "nGetStrokeColor", "nSetStrokeColor", &PathFields::stroke_color);
  path_property(r, vd, "nGetStrokeAlpha", "nSetStrokeAlpha", &PathFields::stroke_alpha);
  path_property(r, vd, "nGetFillColor", "nSetFillColor", &PathFields::fill_color);
  path_property(r, vd, "nGetFillAlpha", "nSetFillAlpha", &PathFields::fill_alpha);
  path_property(r, vd, "nGetTrimPathStart", "nSetTrimPathStart", &PathFields::trim_start);
  path_property(r, vd, "nGetTrimPathEnd", "nSetTrimPathEnd", &PathFields::trim_end);
  path_property(r, vd, "nGetTrimPathOffset", "nSetTrimPathOffset", &PathFields::trim_offset);

  // Tree::draw: the pixel size the canvas scale gives the bounds, the tree
  // drawn at that size (updateBitmapCache), then drawn into the bounds
  // (drawStaging), mirrored for right-to-left layouts. Returns the pixel count.
  r.bind(vd, "nDraw", "(JJJLandroid/graphics/Rect;ZZ)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    Handle jrect = a.h(6);
    if (jrect == kNull) rt.throw_npe("VectorDrawable.nDraw : Rect null");
    rt::Object& ro = rt.nonnull(jrect, "Rect");
    int32_t ltrb[4];
    const char* names[4] = {"left", "top", "right", "bottom"};
    for (int i = 0; i < 4; ++i) {
      rt::Field* f = find_field(ro.klass, names[i], "I");
      if (!f) rt.throw_new("Ljava/lang/InternalError;", "Rect incomplet");
      ltrb[i] = int32_t(ro.fields.at(f->slot));
    }
    SkRect bounds = SkRect::MakeLTRB(float(ltrb[0]), float(ltrb[1]), float(ltrb[2]), float(ltrb[3]));
    sk_sp<SkColorFilter> color_filter = skia_color_filter(rt, a.i64(4));
    bool mirror = a.i32(7) != 0;
    constexpr int kMaxCachedBitmapSize = 2048;  // Tree::MAX_CACHED_BITMAP_SIZE

    SkMatrix matrix;
    with_skia_canvas(rt, a.i64(2), [&](SkCanvas* c) { matrix = c->getTotalMatrix(); });
    float scale_x = 1.0f, scale_y = 1.0f;
    if (matrix.getSkewX() == 0 && matrix.getSkewY() == 0) {
      scale_x = std::fabs(matrix.getScaleX());
      scale_y = std::fabs(matrix.getScaleY());
    }
    int width = std::min(kMaxCachedBitmapSize, int(bounds.width() * scale_x));
    int height = std::min(kMaxCachedBitmapSize, int(bounds.height() * scale_y));
    if (width <= 0 || height <= 0) return rt::ret_int(0);

    // updateBitmapCache, on the staging properties.
    SkBitmap cache;
    cache.allocPixels(SkImageInfo::MakeN32(width, height, kPremul_SkAlphaType));
    cache.eraseColor(SK_ColorTRANSPARENT);
    float root_alpha = 1;
    {
      std::lock_guard<std::mutex> guard(vd_lock());
      auto tree = node(rt, a.i64(0), {Kind::kTree});
      root_alpha = tree->root_alpha;
      SkCanvas out(cache);
      out.scale(float(width) / tree->viewport_width, float(height) / tree->viewport_height);
      if (tree->root) draw_node(rt, &out, *tree->root, tree->anti_alias);
    }
    sk_sp<SkImage> image = cache.asImage();

    // Tree::getPaintFor: filtered, the colour filter, the root alpha.
    SkPaint paint;
    paint.setColorFilter(color_filter);
    paint.setAlpha(U8CPU(root_alpha * 255));
    with_skia_canvas(rt, a.i64(2), [&](SkCanvas* c) {
      int save_count = c->save();
      c->translate(bounds.fLeft, bounds.fTop);
      if (mirror) {
        c->translate(bounds.width(), 0);
        c->scale(-1.0f, 1.0f);
      }
      SkRect dst = SkRect::MakeWH(bounds.width(), bounds.height());
      c->drawImageRect(image, SkRect::MakeWH(float(width), float(height)), dst,
                       SkSamplingOptions(SkFilterMode::kLinear), &paint, SkCanvas::kFast_SrcRectConstraint);
      c->restoreToCount(save_count);
    });
    return rt::ret_int(width * height);
  });

  const char* avd = "Landroid/graphics/drawable/AnimatedVectorDrawable;";
  r.bind(avd, "nCreateAnimatorSet", "()J", [](Runtime&, NativeArgs&) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    auto set = std::make_shared<AnimatorSet>();
    int64_t h = animator_sets().add(set);
    set->handle = h;
    return rt::ret_long(h);
  });
  // setVectorDrawable: the set holds a strong reference on the tree (sp<>).
  r.bind(avd, "nSetVectorDrawableTarget", "(JJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    auto set = animator_set(rt, a.i64(0));
    auto tree = node(rt, a.i64(2), {Kind::kTree});
    ++strong_counts()[tree->handle];
    auto previous = std::move(set->tree);
    set->tree = tree;
    release_tree_locked(previous);
    return 0;
  });
  // addPropertyAnimator: the animator takes the holder and the interpolator.
  r.bind(avd, "nAddAnimator", "(JJJJJII)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    auto set = animator_set(rt, a.i64(0));
    PropertyAnimator anim;
    anim.holder = holder(rt, a.i64(2));
    anim.interpolator = a.i64(4);
    if (anim.interpolator != 0 && !ui_interpolator_exists(anim.interpolator)) {
      rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] Interpolator natif invalide");
    }
    anim.start_delay = a.i64(6);
    anim.duration = a.i64(8);
    int32_t repeat_count = a.i32(10);
    anim.repeat_count = repeat_count < 0 ? UINT32_MAX : uint32_t(repeat_count);
    anim.repeat_mode = a.i32(11);
    anim.total_duration = (int64_t(anim.repeat_count) + 1) * anim.duration + anim.start_delay;
    if (repeat_count == -1) set->infinite = true;
    set->animators.push_back(std::move(anim));
    return 0;
  });
  r.bind(avd, "nCreateGroupPropertyHolder", "(JIFF)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    auto hd = std::make_shared<Holder>(Holder::kGroup);
    hd->target = node(rt, a.i64(0), {Kind::kGroup});
    hd->property_id = a.i32(2);
    hd->float_start = a.f32(3);
    hd->float_end = a.f32(4);
    return rt::ret_long(add_holder(hd));
  });
  r.bind(avd, "nCreatePathDataPropertyHolder", "(JJJ)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    SvgPathData start = svg_path_data(rt, a.i64(2));
    SvgPathData end = svg_path_data(rt, a.i64(4));
    std::lock_guard<std::mutex> guard(vd_lock());
    auto hd = std::make_shared<Holder>(Holder::kPathData);
    hd->target = node(rt, a.i64(0), {Kind::kFullPath, Kind::kClipPath});
    hd->path_start = std::move(start);
    hd->path_end = std::move(end);
    return rt::ret_long(add_holder(hd));
  });
  r.bind(avd, "nCreatePathColorPropertyHolder", "(JIII)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    auto hd = std::make_shared<Holder>(Holder::kPathColor);
    hd->target = node(rt, a.i64(0), {Kind::kFullPath});
    hd->property_id = a.i32(2);
    hd->color_start = a.i32(3);
    hd->color_end = a.i32(4);
    return rt::ret_long(add_holder(hd));
  });
  r.bind(avd, "nCreatePathPropertyHolder", "(JIFF)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    auto hd = std::make_shared<Holder>(Holder::kPath);
    hd->target = node(rt, a.i64(0), {Kind::kFullPath});
    hd->property_id = a.i32(2);
    hd->float_start = a.f32(3);
    hd->float_end = a.f32(4);
    return rt::ret_long(add_holder(hd));
  });
  r.bind(avd, "nCreateRootAlphaPropertyHolder", "(JFF)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(vd_lock());
    auto hd = std::make_shared<Holder>(Holder::kRootAlpha);
    hd->target = node(rt, a.i64(0), {Kind::kTree});
    hd->float_start = a.f32(2);
    hd->float_end = a.f32(3);
    return rt::ret_long(add_holder(hd));
  });
  // setPropertyDataSource: the key frame values, appended to the holder's data.
  r.bind(avd, "nSetPropertyHolderData", "(J[FI)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(2) == kNull) rt.throw_npe({});
    rt::ArrayObject& arr = rt.array(a.h(2), "float[]");
    int32_t length = a.i32(3);
    if (length < 0 || uint32_t(length) > arr.length) rt.throw_new("Ljava/lang/ArrayIndexOutOfBoundsException;", "");
    std::vector<float> data(static_cast<size_t>(length));
    if (length) std::memcpy(data.data(), arr.data.data(), size_t(length) * sizeof(float));
    std::lock_guard<std::mutex> guard(vd_lock());
    auto hd = holder(rt, a.i64(0));
    if (!hd->holds_floats()) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] PropertyValuesHolder sans valeurs float");
    hd->float_data.insert(hd->float_data.begin(), data.begin(), data.end());
    return 0;
  });
  r.bind(avd, "nSetPropertyHolderData", "(J[II)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(2) == kNull) rt.throw_npe({});
    rt::ArrayObject& arr = rt.array(a.h(2), "int[]");
    int32_t length = a.i32(3);
    if (length < 0 || uint32_t(length) > arr.length) rt.throw_new("Ljava/lang/ArrayIndexOutOfBoundsException;", "");
    std::vector<int32_t> data(static_cast<size_t>(length));
    if (length) std::memcpy(data.data(), arr.data.data(), size_t(length) * sizeof(int32_t));
    std::lock_guard<std::mutex> guard(vd_lock());
    auto hd = holder(rt, a.i64(0));
    if (hd->type != Holder::kPathColor) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] PropertyValuesHolder sans valeurs int");
    hd->int_data.insert(hd->int_data.begin(), data.begin(), data.end());
    return 0;
  });
}

// The state of an animator set, for the unit tests.
std::optional<AnimatorSetInfo> animator_set_info(int64_t handle) {
  std::lock_guard<std::mutex> guard(vd_lock());
  auto set = animator_sets().get(handle);
  if (!set) return std::nullopt;
  AnimatorSetInfo info;
  info.animators = set->animators.size();
  info.infinite = set->infinite;
  info.tree = set->tree ? set->tree->handle : 0;
  for (const auto& anim : set->animators) {
    info.total_durations.push_back(anim.total_duration);
    info.data_sizes.push_back(anim.holder->float_data.size() + anim.holder->int_data.size());
  }
  return info;
}

bool vector_drawable_tree_alive(int64_t handle) {
  std::lock_guard<std::mutex> guard(vd_lock());
  auto n = nodes().get(handle);
  return n && n->kind == Kind::kTree;
}

}  // namespace aa::bridge
