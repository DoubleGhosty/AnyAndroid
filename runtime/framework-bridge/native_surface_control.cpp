// ASurfaceControl, ASurfaceTransaction and ASurfaceTransactionStats (libandroid, <android/surface_control.h>): native code
// that composes a window out of layers of its own. After frameworks/base/native/android/surface_control.cpp at
// android-17.0.0_r1, over the layers and the transactions of android.view.SurfaceControl (surface_layers.h).
//
// Not done, and accepted without effect: the damaged region (an image is always composed whole), HDR metadata, headroom
// and look-up tables, the frame rate, the frame timeline, the present time asked for. A buffer is read when its
// transaction is applied; no fence is waited for, since none here stands for work of the graphics card that is not done
// (egl_image.h), and none is given back.
#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "bionic/bionic.h"
#include "common/clock.h"
#include "common/log.h"
#include "dex-engine/jni.h"
#include "elf/elf_loader.h"  // AA_SYSV
#include "framework-bridge/callback_thread.h"
#include "framework-bridge/hardware_buffer.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/native_symbols.h"
#include "framework-bridge/surface_layers.h"

namespace aa::bridge {

namespace {

constexpr const char* kTag = nullptr;  // surface_control.cpp defines none

void check_not_null(const void* p, const char* name) {
  if (!p) native_fatal(kTag, std::string("nullptr passed as ") + name + " argument");
}

struct Rect {  // ARect
  int32_t left, top, right, bottom;
};
void check_valid(const Rect* r, const char* name) {  // Rect::isValid: a width and a height
  if (!r || r->right < r->left || r->bottom < r->top) native_fatal(kTag, std::string("invalid arg passed as ") + name + " argument");
}
std::vector<uint32_t> values_of(const Rect& r) { return {uint32_t(r.left), uint32_t(r.top), uint32_t(r.right), uint32_t(r.bottom)}; }

// --- ASurfaceControl ------------------------------------------------------------------------------

// One per layer, whoever asks for it: the statistics of a transaction name it by the pointer the application has.
struct Control {
  std::shared_ptr<Layer> layer;
  int32_t references = 1;  // with controls_lock
};
std::mutex controls_lock;
std::map<int32_t, Control*>& controls() {
  static auto* m = new std::map<int32_t, Control*>;  // never destroyed
  return *m;
}

void AA_SYSV control_acquire(Control* c) {
  std::lock_guard<std::mutex> guard(controls_lock);
  ++c->references;
}
void AA_SYSV control_release(Control* c) {
  std::unique_ptr<Control> gone;  // the layer too, without the lock
  std::lock_guard<std::mutex> guard(controls_lock);
  if (--c->references > 0) return;
  controls().erase(c->layer->id);
  gone.reset(c);
}
Control* control_of(std::shared_ptr<Layer> layer) {
  if (!layer) return nullptr;
  std::lock_guard<std::mutex> guard(controls_lock);
  Control*& c = controls()[layer->id];
  if (c) ++c->references;
  else c = new Control{std::move(layer)};
  return c;
}
std::shared_ptr<void> hold(Control* c) {
  control_acquire(c);
  return {c, [](void* held) { control_release(static_cast<Control*>(held)); }};
}

Control* AA_SYSV control_from_window(void* window, const char* name) {
  check_not_null(window, "window");
  check_not_null(name, "debug_name");
  const auto parent = layer_of_surface(native_window_surface(window));
  return parent ? control_of(create_buffer_layer(name, *parent)) : nullptr;
}
Control* AA_SYSV control_create(Control* parent, const char* name) {
  check_not_null(parent, "parent");
  check_not_null(name, "debug_name");
  return control_of(create_buffer_layer(name, *parent->layer));
}

int64_t native_object(JNIEnv* env, jobject object, const char* class_name) {
  const JNINativeInterface* f = env->functions;
  jclass cls = f->FindClass(env, class_name);
  if (!cls) return f->ExceptionClear(env), 0;
  int64_t native = 0;
  if (f->IsInstanceOf(env, object, cls)) {
    if (jfieldID id = f->GetFieldID(env, cls, "mNativeObject", "J")) native = f->GetLongField(env, object, id);
  }
  f->DeleteLocalRef(env, cls);
  return native;
}
Control* AA_SYSV control_from_java(JNIEnv* env, jobject object) {
  if (!env) native_fatal(kTag, "nullptr passed to ASurfaceControl_fromJava as env argument");
  if (!object) native_fatal(kTag, "nullptr passed to ASurfaceControl_fromJava as surfaceControlObj argument");
  Control* c = control_of(layer_of_handle(native_object(env, object, "android/view/SurfaceControl")));
  if (!c) native_fatal(kTag, "surfaceControlObj passed to ASurfaceControl_fromJava is not valid");
  return c;
}

// --- ASurfaceTransaction --------------------------------------------------------------------------

std::mutex transactions_lock;
std::map<Transaction*, std::shared_ptr<Transaction>>& transactions() {  // those native code made
  static auto* m = new std::map<Transaction*, std::shared_ptr<Transaction>>;  // never destroyed
  return *m;
}

Transaction* AA_SYSV transaction_create() {
  auto t = new_transaction();
  std::lock_guard<std::mutex> guard(transactions_lock);
  return (transactions()[t.get()] = t).get();
}
void AA_SYSV transaction_delete(Transaction* t) {
  std::shared_ptr<Transaction> gone;  // without the lock
  std::lock_guard<std::mutex> guard(transactions_lock);
  if (auto it = transactions().find(t); it != transactions().end()) {
    gone = std::move(it->second);
    transactions().erase(it);
  }
}
// The transaction of the Java object, which keeps it.
Transaction* AA_SYSV transaction_from_java(JNIEnv* env, jobject object) {
  if (!env) native_fatal(kTag, "nullptr passed to ASurfaceTransaction_fromJava as env argument");
  if (!object) native_fatal(kTag, "nullptr passed to ASurfaceTransaction_fromJava as transactionObj argument");
  const auto t = transaction_of_handle(native_object(env, object, "android/view/SurfaceControl$Transaction"));
  if (!t) native_fatal(kTag, "surfaceControlObj passed to ASurfaceTransaction_fromJava is not valid");
  return t.get();
}
void AA_SYSV transaction_apply(Transaction* t) {
  check_not_null(t, "aSurfaceTransaction");
  apply_transaction(*t);
}

// A control a transaction changes is one of its statistics (registerSurfaceControlForCallback).
void change(Transaction* t, Control* c, LayerOp op) {
  {
    std::lock_guard<std::mutex> guard(t->lock);
    t->callbacks.changes(hold(c));
  }
  op.layer = c->layer->id;
  add_change(*t, std::move(op));
}
void check(Transaction* t, Control* c) {
  check_not_null(t, "aSurfaceTransaction");
  check_not_null(c, "aSurfaceControl");
}
uint32_t bits(float f) { return std::bit_cast<uint32_t>(f); }

void AA_SYSV set_on_complete(Transaction* t, void* context, void(AA_SYSV* call)(void*, void*)) {
  check_not_null(t, "aSurfaceTransaction");
  check_not_null(reinterpret_cast<void*>(call), "func");
  std::lock_guard<std::mutex> guard(t->lock);
  t->callbacks.native.push_back({context, call, true});
}
void AA_SYSV set_on_commit(Transaction* t, void* context, void(AA_SYSV* call)(void*, void*)) {
  check_not_null(t, "aSurfaceTransaction");
  check_not_null(reinterpret_cast<void*>(call), "func");
  std::lock_guard<std::mutex> guard(t->lock);
  t->callbacks.native.push_back({context, call, false});
}

void AA_SYSV reparent(Transaction* t, Control* c, Control* parent) {
  check(t, c);
  change(t, c, {"nativeReparent", 0, {parent ? uint32_t(parent->layer->id) : 0}});
}
void AA_SYSV set_visibility(Transaction* t, Control* c, int8_t visibility) {
  check(t, c);
  if (visibility != 0 && visibility != 1) native_fatal(kTag, "invalid visibility " + std::to_string(visibility));
  change(t, c, {"nativeSetFlags", 0, {visibility ? 0u : uint32_t(kLayerHidden), uint32_t(kLayerHidden)}});
}
void AA_SYSV set_z_order(Transaction* t, Control* c, int32_t z) {
  check(t, c);
  change(t, c, {"nativeSetLayer", 0, {uint32_t(z)}});
}

void give_buffer(Transaction* t, Control* c, HardwareBuffer* b, int32_t fence, std::function<void()> released) {
  if (fence >= 0) shim_function<int AA_SYSV(int)>("close")(fence);
  if (!b) return change(t, c, {kNoBuffer, 0, {}});
  auto given = std::make_shared<LayerBuffer>();
  given->buffer = hold_buffer(b);
  given->released = std::move(released);
  change(t, c, {kSetBuffer, 0, {}, std::move(given)});
}
void AA_SYSV set_buffer(Transaction* t, Control* c, HardwareBuffer* b, int32_t fence) {
  check(t, c);
  give_buffer(t, c, b, fence, nullptr);
}
void AA_SYSV set_buffer_with_release(Transaction* t, Control* c, HardwareBuffer* b, int32_t fence, void* context,
                                     void(AA_SYSV* released)(void* context, int32_t fence)) {
  check(t, c);
  check_not_null(reinterpret_cast<void*>(released), "aReleaseCallback");
  give_buffer(t, c, b, fence, [=] { released(context, -1); });
}

void set_transform(Transaction* t, Control* c, int32_t transform) {
  change(t, c, {"nativeSetBufferTransform", 0, {uint32_t(transform)}});
}
void AA_SYSV set_geometry(Transaction* t, Control* c, const Rect* source, const Rect* destination, int32_t transform) {
  check(t, c);
  check_valid(source, "source");
  check_valid(destination, "destination");
  Rect from = *source;
  from.left = std::max(from.left, 0), from.top = std::max(from.top, 0);
  if (from.right < from.left || from.bottom < from.top) from = {0, 0, -1, -1};  // Rect::makeInvalid
  change(t, c, {"setBufferCrop", 0, values_of(from)});
  change(t, c, {"nativeSetDestinationFrame", 0, values_of(*destination)});
  set_transform(t, c, transform);
}
void AA_SYSV set_crop(Transaction* t, Control* c, const Rect* crop) {
  check(t, c);
  check_valid(crop, "crop");
  change(t, c, {"nativeSetWindowCrop", 0, values_of(*crop)});
}
void AA_SYSV set_position(Transaction* t, Control* c, int32_t x, int32_t y) {
  check(t, c);
  change(t, c, {"nativeSetPosition", 0, {bits(float(x)), bits(float(y))}});
}
void AA_SYSV set_buffer_transform(Transaction* t, Control* c, int32_t transform) {
  check(t, c);
  set_transform(t, c, transform);
}
void AA_SYSV set_scale(Transaction* t, Control* c, float x, float y) {
  check(t, c);
  if (x < 0) native_fatal(kTag, "negative value passed in for xScale");
  if (y < 0) native_fatal(kTag, "negative value passed in for yScale");
  change(t, c, {"nativeSetMatrix", 0, {bits(x), 0, 0, bits(y)}});
}
void AA_SYSV set_transparency(Transaction* t, Control* c, int8_t transparency) {
  check(t, c);
  constexpr int8_t kOpaque = 2;  // ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE
  change(t, c, {"nativeSetFlags", 0, {transparency == kOpaque ? uint32_t(kLayerOpaque) : 0u, uint32_t(kLayerOpaque)}});
}
void AA_SYSV set_back_pressure(Transaction* t, Control* c, bool enabled) {
  check_not_null(c, "aSurfaceControl");
  check_not_null(t, "aSurfaceTransaction");
  change(t, c, {"nativeSetFlags", 0, {enabled ? uint32_t(kLayerBackpressure) : 0u, uint32_t(kLayerBackpressure)}});
}
void AA_SYSV set_alpha(Transaction* t, Control* c, float alpha) {
  check(t, c);
  if (alpha < 0.0f || alpha > 1.0f) native_fatal(kTag, "invalid alpha");
  change(t, c, {"nativeSetAlpha", 0, {bits(alpha)}});
}
void AA_SYSV set_data_space(Transaction* t, Control* c, int32_t data_space) {
  check(t, c);
  change(t, c, {"nativeSetDataSpace", 0, {uint32_t(data_space)}});
}
// Under the layer's buffer and over its bounds, in sRGB whatever the color space it is given in.
void AA_SYSV set_color(Transaction* t, Control* c, float r, float g, float b, float alpha, int32_t /*data_space*/) {
  check(t, c);
  change(t, c, {"setBackgroundColor", 0, {bits(r), bits(g), bits(b), bits(alpha)}});
}

// What only steers the composition of a screen: the control still is one of the transaction's statistics.
void without_effect(Transaction* t, Control* c, const char* what) { change(t, c, {what, 0, {}}); }
void AA_SYSV set_damage(Transaction* t, Control* c, const Rect*, uint32_t) { check(t, c), without_effect(t, c, "surfaceDamage"); }
void AA_SYSV set_hdr_metadata(Transaction* t, Control* c, const void*) { check(t, c), without_effect(t, c, "hdrMetadata"); }
void AA_SYSV set_luts(Transaction* t, Control* c, const void*) { check(t, c), without_effect(t, c, "luts"); }
void AA_SYSV set_desired_present_time(Transaction* t, int64_t) { check_not_null(t, "aSurfaceTransaction"); }
void AA_SYSV set_frame_timeline(Transaction* t, int64_t) { check_not_null(t, "aSurfaceTransaction"); }
void AA_SYSV set_range(Transaction* t, Control* c, float current, float desired) {
  check(t, c);
  const auto refuse = [](const char* which, float value) {
    native_fatal(kTag, std::string("setExtendedRangeBrightness, ") + which + " " + std::to_string(value) + " isn't finite or >= 1.0f");
  };
  if (!std::isfinite(current) || current < 1) refuse("currentBufferRatio", current);
  if (!std::isfinite(desired) || desired < 1) refuse("desiredRatio", desired);
  change(t, c, {"nativeSetExtendedRangeBrightness", 0, {bits(current), bits(desired)}});
}
void AA_SYSV set_headroom(Transaction* t, Control* c, float desired) {
  check(t, c);
  if (!std::isfinite(desired) || (desired < 1 && desired > 0)) {
    native_fatal(kTag, "setDesiredHdrHeadroom, desiredRatio isn't finite && >= 1.0f or 0, got " + std::to_string(desired));
  }
  change(t, c, {"nativeSetDesiredHdrHeadroom", 0, {bits(desired)}});
}
// Transaction::setFrameRate refuses what ValidateFrameRate does, and makes no statistics of its layer.
void AA_SYSV set_frame_rate_strategy(Transaction* t, Control* c, float rate, int8_t compatibility, int8_t strategy) {
  check(t, c);
  if (!valid_frame_rate(rate, compatibility, strategy)) return;
  add_change(*t, {"nativeSetFrameRate", c->layer->id, {bits(rate), uint32_t(compatibility), uint32_t(strategy)}});
}
void AA_SYSV set_frame_rate(Transaction* t, Control* c, float rate, int8_t compatibility) {
  set_frame_rate_strategy(t, c, rate, compatibility, 0);  // ANATIVEWINDOW_CHANGE_FRAME_RATE_ONLY_IF_SEAMLESS
}
void AA_SYSV clear_frame_rate(Transaction* t, Control* c) { set_frame_rate_strategy(t, c, 0, 0, 0); }

// --- ASurfaceTransactionStats ---------------------------------------------------------------------

struct Stats {
  int64_t latch_time = 0;
  bool complete = false;
  const std::vector<std::shared_ptr<void>>* controls = nullptr;
};
void check_complete(const Stats* s) {
  if (!s->complete) native_fatal(kTag, "ASurfaceTransactionStats queried from an incomplete transaction callback");
}
void check_known(const Stats* s, const Control* c) {
  if (std::none_of(s->controls->begin(), s->controls->end(), [&](const auto& one) { return one.get() == c; })) {
    native_fatal(kTag, "ASurfaceControl not found");
  }
}
int64_t AA_SYSV stats_latch_time(const Stats* s) {
  check_not_null(s, "aSurfaceTransactionStats");
  return s->latch_time;
}
int32_t AA_SYSV stats_present_fence(const Stats* s) {
  check_not_null(s, "aSurfaceTransactionStats");
  check_complete(s);
  return -1;
}
void AA_SYSV stats_controls(const Stats* s, Control*** out, size_t* count) {
  check_not_null(s, "aSurfaceTransactionStats");
  check_not_null(out, "outASurfaceControls");
  check_not_null(count, "outASurfaceControlsSize");
  *count = s->controls->size();
  *out = new Control*[*count];
  std::transform(s->controls->begin(), s->controls->end(), *out, [](const auto& one) { return static_cast<Control*>(one.get()); });
}
void AA_SYSV stats_release_controls(Control** list) {
  check_not_null(list, "aSurfaceControls");
  delete[] list;
}
// Fence::SIGNAL_TIME_INVALID: of a buffer without a fence.
int64_t AA_SYSV stats_acquire_time(const Stats* s, const Control* c) {
  check_not_null(s, "aSurfaceTransactionStats");
  check_not_null(c, "aSurfaceControl");
  check_known(s, c);
  return -1;
}
int32_t AA_SYSV stats_release_fence(const Stats* s, const Control* c) {
  check_not_null(s, "aSurfaceTransactionStats");
  check_not_null(c, "aSurfaceControl");
  check_complete(s);
  check_known(s, c);
  return -1;  // nothing reads the buffer before this one any more
}

}  // namespace

void finish_native_transaction(std::vector<NativeTransactionCallback> callbacks, std::vector<std::shared_ptr<void>> controls,
                               std::vector<std::function<void()>> released) {
  if (callbacks.empty() && released.empty()) return;  // the controls go now
  static auto& thread = *new std::shared_ptr<CallbackThread>(std::make_shared<CallbackThread>());  // never destroyed
  thread->post([callbacks = std::move(callbacks), controls = std::move(controls), released = std::move(released),
                latched = clock::monotonic_nanos()] {
    Stats stats{latched, false, &controls};
    for (const auto& one : callbacks) if (!one.complete) one.call(one.context, &stats);
    if (released.empty() && std::none_of(callbacks.begin(), callbacks.end(), [](const auto& one) { return one.complete; })) return;
    // What the transaction changed is on the screen with the next refresh: an application that draws an image each time
    // it is told so draws at its rate.
    const int64_t left = (latched / kVsyncPeriod + 1) * kVsyncPeriod - clock::monotonic_nanos();
    if (left > 0) clock::precise_sleep(left);
    stats.complete = true;
    for (const auto& tell : released) tell();
    for (const auto& one : callbacks) if (one.complete) one.call(one.context, &stats);
  });
}

void* surface_control_symbol(std::string_view name) {
  static const auto* all = new NativeSymbols{
      {"ASurfaceControl_createFromWindow", native_address(&control_from_window)},
      {"ASurfaceControl_create", native_address(&control_create)},
      {"ASurfaceControl_acquire", native_address(&control_acquire)},
      {"ASurfaceControl_release", native_address(&control_release)},
      {"ASurfaceControl_fromJava", native_address(&control_from_java)},
      {"ASurfaceTransaction_create", native_address(&transaction_create)},
      {"ASurfaceTransaction_delete", native_address(&transaction_delete)},
      {"ASurfaceTransaction_fromJava", native_address(&transaction_from_java)},
      {"ASurfaceTransaction_apply", native_address(&transaction_apply)},
      {"ASurfaceTransaction_setOnComplete", native_address(&set_on_complete)},
      {"ASurfaceTransaction_setOnCommit", native_address(&set_on_commit)},
      {"ASurfaceTransaction_reparent", native_address(&reparent)},
      {"ASurfaceTransaction_setVisibility", native_address(&set_visibility)},
      {"ASurfaceTransaction_setZOrder", native_address(&set_z_order)},
      {"ASurfaceTransaction_setBuffer", native_address(&set_buffer)},
      {"ASurfaceTransaction_setBufferWithRelease", native_address(&set_buffer_with_release)},
      {"ASurfaceTransaction_setGeometry", native_address(&set_geometry)},
      {"ASurfaceTransaction_setCrop", native_address(&set_crop)},
      {"ASurfaceTransaction_setPosition", native_address(&set_position)},
      {"ASurfaceTransaction_setBufferTransform", native_address(&set_buffer_transform)},
      {"ASurfaceTransaction_setScale", native_address(&set_scale)},
      {"ASurfaceTransaction_setBufferTransparency", native_address(&set_transparency)},
      {"ASurfaceTransaction_setEnableBackPressure", native_address(&set_back_pressure)},
      {"ASurfaceTransaction_setBufferAlpha", native_address(&set_alpha)},
      {"ASurfaceTransaction_setBufferDataSpace", native_address(&set_data_space)},
      {"ASurfaceTransaction_setColor", native_address(&set_color)},
      {"ASurfaceTransaction_setDamageRegion", native_address(&set_damage)},
      {"ASurfaceTransaction_setHdrMetadata_smpte2086", native_address(&set_hdr_metadata)},
      {"ASurfaceTransaction_setHdrMetadata_cta861_3", native_address(&set_hdr_metadata)},
      {"ASurfaceTransaction_setLuts", native_address(&set_luts)},
      {"ASurfaceTransaction_setDesiredPresentTime", native_address(&set_desired_present_time)},
      {"ASurfaceTransaction_setFrameTimeline", native_address(&set_frame_timeline)},
      {"ASurfaceTransaction_setExtendedRangeBrightness", native_address(&set_range)},
      {"ASurfaceTransaction_setDesiredHdrHeadroom", native_address(&set_headroom)},
      {"ASurfaceTransaction_setFrameRate", native_address(&set_frame_rate)},
      {"ASurfaceTransaction_setFrameRateWithChangeStrategy", native_address(&set_frame_rate_strategy)},
      {"ASurfaceTransaction_clearFrameRate", native_address(&clear_frame_rate)},
      {"ASurfaceTransactionStats_getLatchTime", native_address(&stats_latch_time)},
      {"ASurfaceTransactionStats_getPresentFenceFd", native_address(&stats_present_fence)},
      {"ASurfaceTransactionStats_getASurfaceControls", native_address(&stats_controls)},
      {"ASurfaceTransactionStats_releaseASurfaceControls", native_address(&stats_release_controls)},
      {"ASurfaceTransactionStats_getAcquireTime", native_address(&stats_acquire_time)},
      {"ASurfaceTransactionStats_getPreviousReleaseFenceFd", native_address(&stats_release_fence)},
  };
  return native_symbol(*all, name);
}

}  // namespace aa::bridge
