// android.view.SurfaceControl, SurfaceControl.Transaction and Surface natives
// (G3, ADR-006 J5), each signature checked against the framework.jar of
// Android 17. A SurfaceControl holds what SurfaceFlinger knows of a layer, a
// Transaction collects changes that apply() makes current, and the layer tree
// is composed in software into the display's frames (J9). Natives are bound as
// the real startup path reaches them.
#include <windows.h>

#include "framework-bridge/internal.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <deque>
#include <functional>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "common/clock.h"
#include "common/log.h"
#include "dex-engine/jni.h"
#include "framework-bridge/data_space.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/hardware_buffer.h"
#include "framework-bridge/input_dispatcher.h"
#include "framework-bridge/shared_frames.h"
#include "framework-bridge/skia_bridge.h"
#include "framework-bridge/surface_layers.h"
#include "framework-bridge/video_output.h"
#include "include/core/SkRegion.h"
#include "include/core/SkBitmap.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkImage.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPixmap.h"
#include "include/core/SkRect.h"
#include "include/core/SkSamplingOptions.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;
using S = rt::ApiStatus;

// android.view.DisplayEventReceiver: the vsync of the display (60 Hz, the
// refresh rate DisplayService reports), delivered as SurfaceFlinger's event
// thread does through the receiver's Looper: scheduleVsync asks for the next
// one, which pollOnce of that Looper dispatches at its time (kVsyncPeriod, internal.h).
struct Receiver {
  std::mutex lock;
  std::shared_ptr<rt::GlobalRef> receiver;  // WeakReference<DisplayEventReceiver>
  std::shared_ptr<rt::GlobalRef> data;      // WeakReference<VsyncEventData>
  int64_t queue = 0;                        // MessageQueue.mPtr
  bool scheduled = false;
  int32_t frame = 0;
};

// android.view.InputChannel: one end of a window's input connection. Both ends
// share the connection token (an android.os.Binder) and the connection the
// input dispatcher (input_dispatcher.cpp) publishes events on.
struct Channel {
  std::mutex lock;
  std::string name;
  std::shared_ptr<rt::GlobalRef> token;  // created on first request, shared by dups and the peer
  uint64_t connection = 0;               // shared by the pair, 0 for none
  uint32_t owner = 0;                    // the process that opened the pair when another one (ADR-012 M2b)
};

// android.view.InputEventReceiver: reads a channel's events on a Looper; the
// input dispatcher knows it by its handle.
struct InputReceiver {
  std::shared_ptr<Channel> channel;
};

// Unique across processes (ADR-012 M2b): the process id in the high half.
uint64_t next_connection_id() {
  static std::atomic<uint32_t> next{1};
  return (uint64_t(GetCurrentProcessId()) << 32) | next.fetch_add(1);
}

float op_float(const LayerOp& op, size_t i) {
  float f = 0;
  if (i < op.values.size()) std::memcpy(&f, &op.values[i], 4);
  return f;
}
int32_t op_int(const LayerOp& op, size_t i) { return i < op.values.size() ? int32_t(op.values[i]) : 0; }
LayerRect op_rect(const LayerOp& op) {
  return {float(op_int(op, 0)), float(op_int(op, 1)), float(op_int(op, 2)), float(op_int(op, 3))};
}

// A window's buffer queue (BLASTBufferQueue): the Surfaces it gives draw
// into one persistent buffer (what Surface::lock's copy-back of the previous
// frame amounts to); each post is a frame presented on the layer, with the
// transactions merged into it.
struct BufferQueue {
  std::mutex lock;
  std::string name;
  std::shared_ptr<Layer> layer;
  int32_t layer_id = 0;              // instead of `layer`, for the buffers a transaction gives one (layer_buffers)
  std::function<void()> released;    // of the one shown: LayerBuffer's
  int32_t width = 0, height = 0, format = 0;
  int64_t frame_number = 0;          // of the last frame posted (acquired at once)
  std::shared_ptr<PixelBuffer> pixels = std::make_shared<PixelBuffer>();  // width x height
  // In the first process, for a child's window: where its images are, and the one shown.
  std::unique_ptr<SharedFrameReader> remote;
  const uint32_t* remote_pixels = nullptr;
  bool has_frame = false;            // a frame of the current size was posted
  bool throttled = true;             // Surface.setProducerThrottlingEnabled
  std::shared_ptr<ImageConsumer> consumer;  // instead of a layer: it takes the images
  std::vector<LayerOp> next_frame_ops;  // mergeWithNextTransaction
  Callbacks next_frame_callbacks;

  // The layer that shows it, 0 for none (with the lock held).
  int32_t shown_on() const { return layer ? layer->id : layer_id; }
  // The image shown (with the lock held), null without one of the whole size.
  const uint32_t* image() const {
    if (remote_pixels) return remote_pixels;
    return pixels && pixels->data.size() >= size_t(width) * size_t(height) ? pixels->data.data() : nullptr;
  }
  // The size a consumer asks for, before a canvas draws (with the lock held); false when it takes
  // no image any more.
  bool follow_consumer() {
    int32_t w = 0, h = 0;
    if (!consumer) return true;
    if (!consumer->default_size(w, h)) return false;
    if (w == width && h == height) return true;
    width = w, height = h;
    pixels = std::make_shared<PixelBuffer>(PixelBuffer{std::vector<uint32_t>(size_t(w) * size_t(h), 0)});
    has_frame = false;
    return true;
  }
};

// A Surface (ANativeWindow) of a buffer queue. Locking gives another
// reference to the same surface, released after the post.
struct NativeSurface {
  std::shared_ptr<BufferQueue> queue;
  std::mutex lock;
  bool locked = false;
};

int64_t next_transaction_id() {
  static std::atomic<int64_t> next{1};
  return next.fetch_add(1);
}

// Kind tags: unique across the runtime (tests/check_handle_kinds.cmake).
HandleTable<Layer>& layers() {
  static auto* t = new HandleTable<Layer>(0x1114);  // never destroyed
  return *t;
}

// Every layer by id, for the tree the compositor walks (parents and relative
// layers are known by id).
std::mutex layer_ids_lock;
std::map<int32_t, std::weak_ptr<Layer>>& layer_ids() {
  static auto* m = new std::map<int32_t, std::weak_ptr<Layer>>;  // never destroyed
  return *m;
}

HandleTable<Transaction>& transactions() {
  static auto* t = new HandleTable<Transaction>(0x1115);  // never destroyed
  return *t;
}

HandleTable<BufferQueue>& queues() {
  static auto* t = new HandleTable<BufferQueue>(0x111E);  // never destroyed
  return *t;
}

HandleTable<NativeSurface>& surfaces() {
  static auto* t = new HandleTable<NativeSurface>(0x111F);  // never destroyed
  return *t;
}

HandleTable<Channel>& channels() {
  static auto* t = new HandleTable<Channel>(0x1117);  // never destroyed
  return *t;
}

HandleTable<InputReceiver>& input_receivers() {
  static auto* t = new HandleTable<InputReceiver>(0x1118);  // never destroyed
  return *t;
}

std::shared_ptr<Channel> channel(Runtime& rt, int64_t h) {
  auto c = channels().get(h);
  if (!c) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] InputChannel invalide");
  return c;
}

Handle channel_token(Runtime& rt, Channel& c) {
  std::lock_guard<std::mutex> guard(c.lock);
  if (!c.token) c.token = std::make_shared<rt::GlobalRef>(rt, construct(rt, "Landroid/os/Binder;", "()V", {}));
  return c.token->get();
}

int64_t long_field(Runtime& rt, Handle obj, const char* name) {
  rt::Object& o = rt.nonnull(obj, name);
  rt::Field* f = find_field(o.klass, name, "J");
  if (!f || f->is_static()) rt.throw_new("Ljava/lang/IllegalStateException;", std::string("[AnyAndroid] champ absent : ") + name);
  return int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32));
}

HandleTable<Receiver>& receivers() {
  static auto* t = new HandleTable<Receiver>(0x1116);  // never destroyed
  return *t;
}

void set_long(rt::Object& o, const char* name, int64_t v) {
  rt::Field* f = find_field(o.klass, name, "J");
  if (!f || f->is_static()) return;
  o.fields.at(f->slot) = uint32_t(uint64_t(v));
  o.fields.at(f->slot + 1) = uint32_t(uint64_t(v) >> 32);
}

void set_int(rt::Object& o, const char* name, int32_t v) {
  rt::Field* f = find_field(o.klass, name, "I");
  if (f && !f->is_static()) o.fields.at(f->slot) = uint32_t(v);
}

// What SurfaceFlinger reports with a vsync: one frame timeline, presented one
// period later, the frame interval.
void fill_vsync_data(Runtime& rt, Handle data, int64_t timestamp, int32_t frame) {
  rt::Object& o = rt.nonnull(data, "VsyncEventData");
  rt::Field* timelines = find_field(o.klass, "frameTimelines", "[Landroid/view/DisplayEventReceiver$VsyncEventData$FrameTimeline;");
  if (timelines && o.fields.at(timelines->slot) != kNull) {
    rt::ArrayObject& arr = rt.array(Handle(o.fields.at(timelines->slot)), "FrameTimeline[]");
    if (arr.length > 0) {
      Handle first;
      std::memcpy(&first, arr.data.data(), 4);
      if (first != kNull) {
        rt::Object& t = rt.nonnull(first, "FrameTimeline");
        set_long(t, "vsyncId", frame);
        set_long(t, "expectedPresentationTime", timestamp + kVsyncPeriod);
        set_long(t, "deadline", timestamp + kVsyncPeriod);
      }
    }
  }
  set_int(o, "frameTimelinesLength", 1);
  set_int(o, "preferredFrameTimelineIndex", 0);
  set_long(o, "frameInterval", kVsyncPeriod);
  set_int(o, "numberQueuedBuffers", 0);
}

void deliver_vsync(Runtime& rt, int64_t handle, int64_t timestamp) {
  auto r = receivers().get(handle);
  if (!r) return;  // disposed meanwhile
  std::shared_ptr<rt::GlobalRef> receiver_ref, data_ref;
  int32_t frame;
  {
    std::lock_guard<std::mutex> guard(r->lock);
    r->scheduled = false;
    frame = ++r->frame;
    receiver_ref = r->receiver;
    data_ref = r->data;
  }
  rt::GlobalRef receiver(rt, Handle(rt.call_virtual(receiver_ref->get(), "get", "()Ljava/lang/Object;")));
  if (receiver.get() == kNull) return;  // collected
  rt::GlobalRef data(rt, Handle(rt.call_virtual(data_ref->get(), "get", "()Ljava/lang/Object;")));
  if (data.get() != kNull) fill_vsync_data(rt, data.get(), timestamp, frame);
  rt.call_virtual(receiver.get(), "dispatchVsync", "(JJI)V",
                  {uint32_t(uint64_t(timestamp)), uint32_t(uint64_t(timestamp) >> 32), 0, 0, uint32_t(frame)});
}

std::shared_ptr<Transaction> transaction(Runtime& rt, int64_t h) {
  auto t = transactions().get(h);
  if (!t) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] SurfaceControl.Transaction invalide");
  return t;
}

std::shared_ptr<Layer> layer(Runtime& rt, int64_t h) {
  auto l = layers().get(h);
  if (!l) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] SurfaceControl invalide");
  return l;
}

std::shared_ptr<BufferQueue> queue(Runtime& rt, int64_t h) {
  auto q = queues().get(h);
  if (!q) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] BLASTBufferQueue invalide");
  return q;
}

// A signaled fence (SyncFence's native): its signal time, references held
// by the Java objects that share it (nIncRef).
struct Fence {
  int64_t signal_time = 0;
  std::atomic<int32_t> refs{1};
};

HandleTable<Fence>& fences() {
  static auto* t = new HandleTable<Fence>(0x1120);  // never destroyed
  return *t;
}

void release_fence(int64_t h) {
  auto f = fences().get(h);
  if (f && f->refs.fetch_sub(1) == 1) fences().remove(h);
}

// TransactionCompletedListener: the transaction is committed, then
// presented at once (latch and present at the same time).
void run_callbacks(Runtime& rt, const Callbacks& callbacks) {
  for (const auto& listener : callbacks.committed) {
    rt.call_virtual(listener->get(), "onTransactionCommitted", "()V");
  }
  if (callbacks.completed.empty()) return;
  int64_t now = clock::monotonic_nanos();
  for (const auto& listener : callbacks.completed) {
    auto f = std::make_shared<Fence>();
    f->signal_time = now;
    int64_t fh = fences().add(std::move(f));
    Handle stats = construct(rt, "Landroid/view/SurfaceControl$TransactionStats;", "(JJ)V",
                             {uint32_t(uint64_t(now)), uint32_t(uint64_t(now) >> 32), uint32_t(uint64_t(fh)),
                              uint32_t(uint64_t(fh) >> 32)});
    rt.call_virtual(listener->get(), "accept", "(Ljava/lang/Object;)V", {stats});
  }
}


// --- Layers of child processes (ADR-012 M2a) ---------------------------------------------------
//
// The display is composed by the first process (system_server), as SurfaceFlinger composes the
// layers of every application. A child process keeps its layers, transactions and buffers as
// here, and also tells the first process over its link (frame kSurface, in order with its Binder
// transactions): the layers it creates (ids of a range of its own), the changes its transactions
// apply, and each frame it posts, whose pixels it leaves in a named mapping. The first process
// applies them to its own layer tree and composes. A SurfaceControl travels in a Parcel as its
// layer's id (relayout gives the window manager the window's layer the client created).

bool in_child() { return !libcore_config().binder_pipe.empty(); }

// The first id of a child's layers: its own range, below 2^31.
int32_t child_layer_base(uint32_t pid) { return int32_t(((pid % 32000) + 1) << 16); }

void look_for_released_layers();

std::shared_ptr<Layer> layer_by_id(int32_t id) {
  std::lock_guard<std::mutex> guard(layer_ids_lock);
  auto it = layer_ids().find(id);
  return it == layer_ids().end() ? nullptr : it->second.lock();
}

// What the buffers that are not shown any more have to tell their owners (LayerBuffer::released): finish_native_transaction.
using Released = std::vector<std::function<void()>>;
void take_buffer_away(int32_t layer, Released& released);

// One change, as the setter that recorded it describes it.
void apply_op(const LayerOp& op, Released& released) {
  auto l = layer_by_id(op.layer);
  if (!l) return;  // released meanwhile
  if (op.name == kNoBuffer) return take_buffer_away(op.layer, released);
  std::lock_guard<std::mutex> guard(l->lock);
  if (op.name == "nativeSetPosition") {
    l->placement.x = op_float(op, 0), l->placement.y = op_float(op, 1);
  } else if (op.name == "nativeSetMatrix") {
    l->placement.dsdx = op_float(op, 0), l->placement.dtdx = op_float(op, 1);
    l->placement.dtdy = op_float(op, 2), l->placement.dsdy = op_float(op, 3);
  } else if (op.name == "nativeSetScale") {
    l->placement.dsdx = op_float(op, 0), l->placement.dsdy = op_float(op, 1);
    l->placement.dtdx = l->placement.dtdy = 0;
  } else if (op.name == "nativeSetAlpha") {
    l->alpha = op_float(op, 0);
  } else if (op.name == "nativeSetLayer") {
    l->z = op_int(op, 0), l->relative_to = 0;
  } else if (op.name == "nativeSetRelativeLayer") {
    l->relative_to = op_int(op, 0), l->z = op_int(op, 1);
  } else if (op.name == "nativeReparent") {
    l->parent = op_int(op, 0), l->offscreen = l->parent == 0;
    if (!in_child() && l->offscreen && l->holders.empty()) look_for_released_layers();
  } else if (op.name == "nativeSetFlags") {
    int32_t flags = op_int(op, 0), mask = op_int(op, 1);
    l->state_flags = (l->state_flags & ~mask) | (flags & mask);
    l->hidden = (l->state_flags & kLayerHidden) != 0;
  } else if (op.name == "nativeSetCrop") {
    l->crop = {op_float(op, 0), op_float(op, 1), op_float(op, 2), op_float(op, 3)};
  } else if (op.name == "nativeSetWindowCrop") {  // the same with whole numbers
    l->crop = op_rect(op);
  } else if (op.name == "setBufferCrop") {
    l->buffer_crop = op_rect(op);
  } else if (op.name == "nativeSetDestinationFrame") {
    l->destination = op_rect(op);
  } else if (op.name == "nativeSetBufferTransform") {
    l->buffer_transform = op_int(op, 0);
  } else if (op.name == "nativeSetDataSpace") {
    l->data_space = op_int(op, 0);
  } else if (op.name == "setBackgroundColor") {
    for (int i = 0; i < 4; ++i) l->background[i] = op_float(op, size_t(i));
  } else if (op.name == "nativeSetColor") {
    for (int i = 0; i < 3; ++i) l->color[i] = op_float(op, size_t(i));
    l->has_color = true;
  } else {
    l->properties[op.name] = op.values;
  }
}

void call_back_released(Released released) {
  if (!released.empty()) finish_native_transaction({}, {}, std::move(released));
}

// The messages a child sends (first byte: kind).
// kLayerHeld: it has a SurfaceControl of a layer it did not create; kLayerReleased: it has none left
// of a layer, its own or that one.
// kLayerBuffer: a frame that shows with the kLayerOps that follows, a transaction's.
enum SurfaceMessage : uint8_t {
  kLayerCreated = 1, kLayerOps = 2, kLayerFrame = 3, kLayerHeld = 4, kLayerReleased = 5, kLayerBuffer = 6
};

void put_u32(std::string& out, uint32_t v) { out.append(reinterpret_cast<const char*>(&v), 4); }
void put_str(std::string& out, const std::string& v) {
  put_u32(out, uint32_t(v.size()));
  out += v;
}
bool get_u32(const std::string& in, size_t& at, uint32_t& v) {
  if (at + 4 > in.size()) return false;
  std::memcpy(&v, in.data() + at, 4);
  at += 4;
  return true;
}
bool get_str(const std::string& in, size_t& at, std::string& v) {
  uint32_t n;
  if (!get_u32(in, at, n) || at + n > in.size()) return false;
  v.assign(in.data() + at, n);
  at += n;
  return true;
}

void put_ops(std::string& out, const std::vector<LayerOp>& ops) {
  put_u32(out, uint32_t(std::count_if(ops.begin(), ops.end(), [](const LayerOp& op) { return !op.buffer; })));
  for (const auto& op : ops) {
    if (op.buffer) continue;
    put_u32(out, uint32_t(op.layer));
    put_str(out, op.name);
    put_u32(out, uint32_t(op.values.size()));
    for (uint32_t v : op.values) put_u32(out, v);
  }
}

bool get_ops(const std::string& in, size_t& at, std::vector<LayerOp>& ops) {
  uint32_t n;
  if (!get_u32(in, at, n) || n > 100000) return false;
  for (uint32_t i = 0; i < n; ++i) {
    LayerOp op;
    uint32_t id, count;
    if (!get_u32(in, at, id) || !get_str(in, at, op.name) || !get_u32(in, at, count) || count > 64) return false;
    op.layer = int32_t(id);
    op.values.resize(count);
    for (auto& v : op.values) if (!get_u32(in, at, v)) return false;
    ops.push_back(std::move(op));
  }
  return true;
}

void send_ops(const std::vector<LayerOp>& ops) {
  if (ops.empty()) return;  // those of buffers alone are sent: their frames wait for it
  std::string m(1, char(kLayerOps));
  put_ops(m, ops);
  surface_send_to_parent(m);
}

// A child's frames, by layer id (shared_frames.h): in a mapping kept until the size changes or the
// layer goes, under a new name each time.
std::mutex frame_writers_lock;
std::map<int32_t, std::shared_ptr<SharedFrameWriter>>& frame_writers() {
  static auto* m = new std::map<int32_t, std::shared_ptr<SharedFrameWriter>>;  // never destroyed
  return *m;
}

void send_frame(BufferQueue& q, SurfaceMessage kind = kLayerFrame) {
  std::lock_guard<std::mutex> guard(q.lock);
  const int32_t id = q.shown_on();
  if (!id || q.width <= 0 || q.height <= 0) return;
  const uint32_t* image = q.image();
  if (!image) return;
  const size_t pixels = size_t(q.width) * size_t(q.height);
  std::shared_ptr<SharedFrameWriter> writer;
  {
    std::lock_guard<std::mutex> wguard(frame_writers_lock);
    auto& slot = frame_writers()[id];
    if (!slot || slot->pixels() != pixels) {
      static uint32_t serial = 0;
      slot = SharedFrameWriter::create("Local\\anyandroid-surface-" + std::to_string(GetCurrentProcessId()) + "-" +
                                           std::to_string(id) + "-" + std::to_string(++serial),
                                       pixels);
    }
    writer = slot;
  }
  if (!writer || !writer->write(image, uint32_t(q.width), uint32_t(q.height), uint32_t(q.format))) return;
  std::string m(1, char(kind));
  put_u32(m, uint32_t(id));
  put_u32(m, uint32_t(pixels));
  put_str(m, writer->name());
  surface_send_to_parent(m);
}

// In the first process: the buffer queues of the children's windows, by layer id.
std::mutex remote_lock;
std::map<int32_t, std::shared_ptr<BufferQueue>>& remote_queues() {
  static auto* m = new std::map<int32_t, std::shared_ptr<BufferQueue>>;  // never destroyed
  return *m;
}

// The buffers this process gave layers (Transaction::setBuffer), by layer id: each as a queue of its own, whose one image
// is the picture of the buffer.
std::mutex layer_buffers_lock;
std::map<int32_t, std::shared_ptr<BufferQueue>>& layer_buffers() {
  static auto* m = new std::map<int32_t, std::shared_ptr<BufferQueue>>;  // never destroyed
  return *m;
}

// --- How long a layer lives ---------------------------------------------------------------------
//
// The process that composes keeps the layers of all processes, as SurfaceFlinger does: one leaves
// when no SurfaceControl is left of it and it has no parent (RequestedLayerState::canBeDestroyed),
// and those under it that nobody holds go with it (LayerLifecycleManager::onHandlesDestroyed). A
// SurfaceControl in a Parcel or a Transaction, which a Binder reference keeps on Android, is only an
// id here: a layer nobody holds is kept a moment, for the one about to read or apply it.
std::map<int32_t, std::shared_ptr<Layer>>& layer_tree() {  // with layer_ids_lock
  static auto* m = new std::map<int32_t, std::shared_ptr<Layer>>;  // never destroyed
  return *m;
}
std::atomic<int64_t> unheld_layer_nanos{2000000000};

void drop_released_layers();
void present_display();

// One look at the layers nobody holds, once the time to keep them has passed.
void look_for_released_layers() {
  static std::atomic<bool> set{false};
  static PTP_TIMER timer = CreateThreadpoolTimer(
      [](PTP_CALLBACK_INSTANCE, void*, PTP_TIMER) {
        set = false;
        drop_released_layers();
      },
      nullptr, nullptr);
  if (!timer || set.exchange(true)) return;
  const int64_t ticks = -(unheld_layer_nanos / 100 + 10000);  // relative, a millisecond past it
  FILETIME due{DWORD(uint64_t(ticks)), DWORD(uint64_t(ticks) >> 32)};
  SetThreadpoolTimer(timer, &due, 0, 0);
}

void hold_layer(Layer& l, uint32_t pid) {
  std::lock_guard<std::mutex> guard(l.lock);
  ++l.holders[pid];
}
void release_layer(Layer& l, uint32_t pid) {
  {
    std::lock_guard<std::mutex> guard(l.lock);
    auto one = l.holders.find(pid);
    if (one == l.holders.end()) return;
    if (--one->second <= 0) l.holders.erase(one);
    if (!l.holders.empty()) return;
    l.unheld_since = clock::monotonic_nanos();
  }
  look_for_released_layers();
}

// A new layer, known by its id; in the tree where the display is composed.
void add_layer(const std::shared_ptr<Layer>& l) {
  std::shared_ptr<Layer> old;  // destroyed without the lock
  std::lock_guard<std::mutex> guard(layer_ids_lock);
  layer_ids()[l->id] = l;
  if (!in_child()) old = std::exchange(layer_tree()[l->id], l);
}

int32_t next_layer_id() {
  static std::atomic<int32_t> next{1};
  return next.fetch_add(1);
}

// What the flags given to createSurface make of a layer (RequestedLayerState).
void set_create_flags(Layer& l, int32_t flags) {
  // ISurfaceComposerClient: eHidden, eOpaque, eNotAddToRoot (SurfaceControl's NOT_ADD_TO_ROOT), eFXSurfaceMask, eFXSurfaceEffect.
  constexpr int32_t kHidden = 0x4, kOpaque = 0x400, kNotAddToRoot = 0x8000, kFxMask = 0xF0000, kFxEffect = 0x20000;
  l.create_flags = flags;
  if (flags & kHidden) l.state_flags |= kLayerHidden;
  if (flags & kOpaque) l.state_flags |= kLayerOpaque;
  l.hidden = (flags & kHidden) != 0;
  l.offscreen = l.parent == 0 && (flags & kNotAddToRoot) != 0;
  l.effect = (flags & kFxMask) == kFxEffect;
}

// SurfaceComposerClient::createSurface, for this process.
std::shared_ptr<Layer> create_layer(std::string name, int32_t width, int32_t height, int32_t format, int32_t flags,
                                    int32_t parent) {
  auto l = std::make_shared<Layer>();
  // A child's layers have ids of its own range (ADR-012 M2a).
  l->id = in_child() ? child_layer_base(GetCurrentProcessId()) + (next_layer_id() & 0xFFFF) : next_layer_id();
  l->name = std::move(name);
  l->width = width, l->height = height, l->format = format;
  l->parent = parent;
  set_create_flags(*l, flags);
  add_layer(l);
  if (in_child()) {  // the compositor's tree gets it too
    std::string m(1, char(kLayerCreated));
    put_u32(m, uint32_t(l->id));
    put_u32(m, uint32_t(l->parent));
    put_u32(m, uint32_t(l->width));
    put_u32(m, uint32_t(l->height));
    put_u32(m, uint32_t(l->format));
    put_u32(m, uint32_t(l->create_flags));
    put_str(m, l->name);
    surface_send_to_parent(m);
  }
  return l;
}

// What a SurfaceControl of this process has of a layer: where the display is composed, the last
// copy counts as one release.
std::shared_ptr<Layer> held_here(std::shared_ptr<Layer> l) {
  if (in_child()) return l;
  hold_layer(*l, 0);
  Layer* raw = l.get();
  return {raw, [l = std::move(l)](Layer*) { release_layer(*l, 0); }};
}

// Takes layers out of the tree, with their windows' images.
void drop_layers(const std::vector<std::shared_ptr<Layer>>& gone) {
  Released released;
  for (const auto& l : gone) {
    take_buffer_away(l->id, released);
    std::shared_ptr<BufferQueue> q;
    {
      std::lock_guard<std::mutex> guard(remote_lock);
      if (auto it = remote_queues().find(l->id); it != remote_queues().end()) {
        q = std::move(it->second);
        remote_queues().erase(it);
      }
    }
    if (!q) continue;
    // Someone may be composing it, and what was last presented still names it.
    std::unique_ptr<SharedFrameReader> images;
    std::lock_guard<std::mutex> guard(q->lock);
    q->layer = nullptr;
    q->has_frame = false;
    q->remote_pixels = nullptr;
    images = std::move(q->remote);
  }
  call_back_released(std::move(released));
}

void drop_released_layers() {
  std::vector<std::shared_ptr<Layer>> gone;
  bool later = false;
  size_t left = 0;
  {
    const int64_t since = clock::monotonic_nanos() - unheld_layer_nanos;
    std::lock_guard<std::mutex> guard(layer_ids_lock);
    for (size_t before = size_t(-1); before != gone.size();) {  // until no more parent goes
      before = gone.size();
      for (auto it = layer_tree().begin(); it != layer_tree().end();) {
        bool goes = false;
        {
          Layer& l = *it->second;
          std::lock_guard<std::mutex> lguard(l.lock);
          if (l.holders.empty() && (l.parent == 0 || !layer_tree().count(l.parent))) {
            goes = l.unheld_since <= since;
            later |= !goes;
          }
        }
        if (!goes) {
          ++it;
          continue;
        }
        layer_ids().erase(it->first);
        gone.push_back(std::move(it->second));
        it = layer_tree().erase(it);
      }
    }
    left = layer_tree().size();
  }
  if (later) look_for_released_layers();
  if (gone.empty()) return;
  drop_layers(gone);
  if (log::enabled(log::Level::Debug)) {
    std::string d = std::to_string(gone.size()) + " couche(s) libérée(s), " + std::to_string(left) + " dans l'arbre :";
    for (const auto& l : gone) d += " [" + l->name + "]";
    log::debug("compositeur", d);
  }
  present_display();
}

}  // namespace

// In a child: its last SurfaceControl of a layer is gone.
void layer_released_here(int32_t id) {
  if (id == 0 || !in_child()) return;
  Released released;
  take_buffer_away(id, released);
  call_back_released(std::move(released));
  std::shared_ptr<SharedFrameWriter> writer;
  {
    std::lock_guard<std::mutex> guard(frame_writers_lock);
    if (auto it = frame_writers().find(id); it != frame_writers().end()) {
      writer = std::move(it->second);
      frame_writers().erase(it);
    }
  }
  std::string m(1, char(kLayerReleased));
  put_u32(m, uint32_t(id));
  surface_send_to_parent(m);
}

namespace {

// PixelFormat values whose buffers are opaque (OPAQUE, RGBX_8888, RGB_888,
// RGB_565): BLASTBufferQueue gives them an RGBX buffer.
bool opaque_format(int32_t format) { return format == -1 || format == 2 || format == 3 || format == 4; }

int32_t rect_field(Runtime& rt, Handle rect, const char* name) {
  rt::Object& o = rt.nonnull(rect, "Rect");
  rt::Field* f = find_field(o.klass, name, "I");
  if (!f || f->is_static()) rt.throw_new("Ljava/lang/NoSuchFieldError;", name);
  return int32_t(o.fields.at(f->slot));
}

// The host's frame listener (set_frame_listener).
std::mutex frame_listener_lock;
std::shared_ptr<std::function<void(const PostedFrame&)>>& frame_listener_slot() {
  static auto* slot = new std::shared_ptr<std::function<void(const PostedFrame&)>>;  // never destroyed
  return *slot;
}
std::shared_ptr<std::function<void(const PostedFrame&)>> frame_listener() {
  std::lock_guard<std::mutex> guard(frame_listener_lock);
  return frame_listener_slot();
}

static std::mutex active_buffer_queues_lock;
static std::vector<std::weak_ptr<BufferQueue>>& active_buffer_queues =
    *new std::vector<std::weak_ptr<BufferQueue>>;  // never destroyed

// --- Buffers of transactions ---------------------------------------------------------------------

// The layer shows no buffer of this process any more; in the process that composes, none of a child's either.
void take_buffer_away(int32_t layer, Released& released) {
  std::shared_ptr<BufferQueue> own, remote;
  {
    std::lock_guard<std::mutex> guard(layer_buffers_lock);
    if (auto it = layer_buffers().find(layer); it != layer_buffers().end()) {
      own = std::move(it->second);
      layer_buffers().erase(it);
    }
  }
  {
    std::lock_guard<std::mutex> guard(remote_lock);
    if (auto it = remote_queues().find(layer); it != remote_queues().end()) remote = it->second;
  }
  if (own) {
    std::lock_guard<std::mutex> guard(own->lock);
    own->has_frame = false, own->layer_id = 0;
    if (own->released) released.push_back(std::move(own->released));
  }
  if (remote) {
    std::lock_guard<std::mutex> guard(remote->lock);
    remote->has_frame = false;
  }
}

// The picture of a buffer, as the images the compositor draws; null for a format that is not a picture.
std::shared_ptr<PixelBuffer> picture_of(HardwareBuffer& b) {
  static auto& pictures = *new PixelBufferPool;  // never destroyed
  static std::mutex one_at_a_time;
  std::lock_guard<std::mutex> guard(one_at_a_time);
  std::shared_ptr<PixelBuffer> p = pictures.take(size_t(b.description.width) * b.description.height);
  return buffer_rgba(b, p->data.data()) ? p : nullptr;
}

// Its layer shows a buffer whose picture was taken.
void show_buffer(const LayerOp& op, std::shared_ptr<PixelBuffer> picture, Released& released) {
  const BufferDescription& d = op.buffer->buffer->description;
  if (!layer_by_id(op.layer)) {  // released meanwhile
    if (op.buffer->released) released.push_back(op.buffer->released);
    return;
  }
  std::shared_ptr<BufferQueue> q;
  {
    std::lock_guard<std::mutex> guard(layer_buffers_lock);
    auto& slot = layer_buffers()[op.layer];
    if (!slot) {
      slot = std::make_shared<BufferQueue>();
      slot->layer_id = op.layer;
      std::lock_guard<std::mutex> aguard(active_buffer_queues_lock);
      std::erase_if(active_buffer_queues, [](const std::weak_ptr<BufferQueue>& one) { return one.expired(); });
      active_buffer_queues.push_back(slot);
    }
    q = slot;
  }
  std::lock_guard<std::mutex> guard(q->lock);
  if (q->released) released.push_back(std::move(q->released));
  q->released = op.buffer->released;
  q->pixels = std::move(picture);
  q->width = int32_t(d.width), q->height = int32_t(d.height);
  q->format = d.format == kBufferRgba8888 || d.format == kBufferBgra8888 || d.format == kBufferRgbaF16 ||
                      d.format == kBufferRgba1010102 || d.format == kBufferRgba10101010 ? int32_t(kBufferRgba8888)
                                                                                        : int32_t(kBufferRgbx8888);
  q->frame_number++;
  q->has_frame = true;
}

std::mutex presenting;  // one presentation at a time

// The changes of a transaction, here and, from a child process, where the display is composed.
void apply_ops(const std::vector<LayerOp>& ops, Released& released) {
  std::vector<std::shared_ptr<PixelBuffer>> pictures(ops.size());
  bool buffers = false;
  for (size_t i = 0; i < ops.size(); ++i) {
    if (!ops[i].buffer) continue;
    buffers = true;
    pictures[i] = picture_of(*ops[i].buffer->buffer);
    if (!pictures[i]) {
      log::warn("compositeur", "tampon d'un format qui ne se montre pas : " + std::to_string(ops[i].buffer->buffer->description.format));
    }
  }
  {
    // Buffers and what goes with them (their place, their part) are shown together.
    std::unique_lock<std::mutex> together(presenting, std::defer_lock);
    if (buffers) together.lock();
    for (size_t i = 0; i < ops.size(); ++i) {
      if (pictures[i]) {
        show_buffer(ops[i], std::move(pictures[i]), released);
      } else if (ops[i].buffer) {
        take_buffer_away(ops[i].layer, released);
        if (ops[i].buffer->released) released.push_back(ops[i].buffer->released);
      } else {
        apply_op(ops[i], released);
      }
    }
  }
  if (!in_child()) return;
  for (const auto& op : ops) {
    if (!op.buffer) continue;
    std::shared_ptr<BufferQueue> q;
    {
      std::lock_guard<std::mutex> guard(layer_buffers_lock);
      if (auto it = layer_buffers().find(op.layer); it != layer_buffers().end()) q = it->second;
    }
    if (q) send_frame(*q, kLayerBuffer);
  }
  send_ops(ops);
}

// --- Composition (SurfaceFlinger) ---------------------------------------------
//
// The layer tree as SurfaceFlinger builds it (LayerHierarchy,
// LayerSnapshotBuilder): a layer shows when its chain of parents reaches a
// root that is in the tree, none of them hidden; its transform (position and
// matrix, or the rectangle its buffer is stretched over) and alpha multiply
// down that chain, and its bounds are those of its buffer and of its crop within
// its parent's. Siblings are drawn by z, then id; a child of negative z below its
// parent; a layer with a relative z among the children of its relative parent. A
// buffer layer is drawn through its transform, filtered when that scales it (a
// SurfaceView with a fixed size), an effect layer with a color fills its bounds.
// Not done: corner radii, shadows, blur, color transforms.

LayerRect box_of(std::initializer_list<std::pair<float, float>> points) {
  LayerRect r{INFINITY, INFINITY, -INFINITY, -INFINITY};
  for (const auto& [x, y] : points) {
    r = {std::min(r.left, x), std::min(r.top, y), std::max(r.right, x), std::max(r.bottom, y)};
  }
  return r;
}

// The bounds of a parent in the space of a layer placed `at` in it (Transform::inverse().transform); empty for a layer
// without a surface, which shows nothing (LayerSnapshot::isTransformValid).
LayerRect seen_from(const Placement& at, const LayerRect& bounds) {
  const float det = at.dsdx * at.dsdy - at.dtdy * at.dtdx;
  if (!std::isfinite(det) || det == 0 || bounds.empty()) return {};
  const auto back = [&](float x, float y) {
    x -= at.x, y -= at.y;
    return std::pair<float, float>{(at.dsdy * x - at.dtdy * y) / det, (at.dsdx * y - at.dtdx * x) / det};
  };
  return box_of({back(bounds.left, bounds.top), back(bounds.right, bounds.top), back(bounds.left, bounds.bottom),
                 back(bounds.right, bounds.bottom)});
}

constexpr int32_t kFlipH = 1, kFlipV = 2, kRot90 = 4;  // NATIVE_WINDOW_TRANSFORM_*

// RequestedLayerState::getTransform: `width` and `height`, of the buffer as it is shown, 0 without one.
Placement place_of(const Placement& placement, LayerRect to, int32_t width, int32_t height) {
  if (to.empty()) return placement;
  const float w = to.width(), h = to.height();
  const float left = std::max(to.left, 0.0f), top = std::max(to.top, 0.0f);
  if (width <= 0 || height <= 0) return {1, 0, 0, 1, left, top};
  return {w / float(width), 0, 0, h / float(height), left, top};
}

// One thing to draw: a buffer (queue) or a color.
struct DrawItem {
  int32_t id = 0;
  std::string name;
  std::shared_ptr<BufferQueue> queue;  // null for a color layer
  int64_t frame_number = 0;
  int32_t width = 0, height = 0;  // of the buffer
  Placement placement;
  float alpha = 1;
  float color[3] = {0, 0, 0};
  LayerRect bounds;           // what it may cover, in the layer's space
  LayerRect crop;             // the part of the buffer shown over the whole of it, empty for all
  int32_t transform = 0;      // and how that part is turned
  bool opaque = false;        // whatever the buffer's alpha says
  int32_t data_space = 0;
  // setTransparentRegionHint: left, top, right, bottom of each rectangle, in the layer's space.
  std::vector<uint32_t> transparent;
  bool operator==(const DrawItem& o) const {
    return id == o.id && queue == o.queue && frame_number == o.frame_number && width == o.width &&
           height == o.height && placement == o.placement && alpha == o.alpha && color[0] == o.color[0] &&
           color[1] == o.color[1] && color[2] == o.color[2] && bounds == o.bounds && crop == o.crop &&
           transform == o.transform && opaque == o.opaque && data_space == o.data_space && transparent == o.transparent;
  }
  // The size of the buffer as it is shown: turned.
  int32_t shown_width() const { return transform & kRot90 ? height : width; }
  int32_t shown_height() const { return transform & kRot90 ? width : height; }
  // Its bounds leave nothing out, but what an inverse of a scale loses.
  bool unbounded() const { return bounds.covers({0.01f, 0.01f, float(shown_width()) - 0.01f, float(shown_height()) - 0.01f}); }
  // Nothing of the buffer is left out, and it is as it was drawn.
  bool whole() const { return crop.empty() && transform == 0 && data_space == 0 && transparent.empty() && unbounded(); }
};

std::vector<DrawItem> layers_to_draw() {
  struct Node {
    int32_t id = 0, parent = 0, relative_to = 0, z = 0;
    Placement placement;
    float alpha = 1;
    bool hidden = false, offscreen = false, effect = false, has_color = false, opaque = false;
    float color[3] = {0, 0, 0}, background[4] = {0, 0, 0, 0};
    LayerRect crop, buffer_crop, destination;
    int32_t transform = 0, data_space = 0;
    std::string name;
    std::shared_ptr<BufferQueue> queue;
    int64_t frame_number = 0;
    int32_t width = 0, height = 0;
    std::vector<uint32_t> transparent;
  };
  std::map<int32_t, Node> nodes;
  {
    std::vector<std::shared_ptr<Layer>> live;
    {
      std::lock_guard<std::mutex> guard(layer_ids_lock);
      for (auto it = layer_ids().begin(); it != layer_ids().end();) {
        if (auto l = it->second.lock()) {
          live.push_back(std::move(l));
          ++it;
        } else {
          it = layer_ids().erase(it);
        }
      }
    }
    for (const auto& l : live) {
      std::lock_guard<std::mutex> guard(l->lock);
      Node& n = nodes[l->id];
      n.id = l->id, n.parent = l->parent, n.relative_to = l->relative_to, n.z = l->z;
      n.placement = l->placement, n.alpha = l->alpha;
      n.hidden = l->hidden, n.offscreen = l->offscreen, n.effect = l->effect, n.has_color = l->has_color;
      std::copy(l->color, l->color + 3, n.color);
      std::copy(l->background, l->background + 4, n.background);
      n.crop = l->crop, n.buffer_crop = l->buffer_crop, n.destination = l->destination;
      n.transform = l->buffer_transform & (kFlipH | kFlipV | kRot90);
      // That of the display needs no conversion; nor does one Skia does not know get any.
      if (const auto space = l->data_space ? color_space_of(l->data_space) : nullptr; space && !space->isSRGB()) n.data_space = l->data_space;
      n.opaque = (l->state_flags & kLayerOpaque) != 0;
      n.name = l->name;
      if (auto t = l->properties.find("nativeSetTransparentRegionHint"); t != l->properties.end()) {
        n.transparent = t->second;
      }
    }
  }
  {
    std::lock_guard<std::mutex> guard(active_buffer_queues_lock);
    for (auto& wp : active_buffer_queues) {
      auto q = wp.lock();
      if (!q) continue;
      std::lock_guard<std::mutex> qguard(q->lock);
      if (!q->has_frame || q->width <= 0 || q->height <= 0) continue;
      auto it = nodes.find(q->shown_on());
      if (it == nodes.end()) continue;
      it->second.queue = q;
      it->second.frame_number = q->frame_number;
      it->second.width = q->width;
      it->second.height = q->height;
    }
  }

  // Through the parents: in the tree, visible, transform, alpha and bounds (LayerSnapshotBuilder::updateLayerBounds).
  struct Resolved {
    bool on_screen = false, visible = false;
    Placement placement;
    float alpha = 1;
    LayerRect bounds;
  };
  // getMaxDisplayBounds: of the layers without a parent.
  const float far_x = float(display_width()) * 10, far_y = float(display_height()) * 10;
  const auto place = [](Resolved& r, const Node& n, const Placement& parent, const LayerRect& parent_bounds) {
    const bool turned = (n.transform & kRot90) != 0;
    const LayerRect buffer{0, 0, float(turned ? n.height : n.width), float(turned ? n.width : n.height)};
    const Placement at = place_of(n.placement, n.destination, int32_t(buffer.right), int32_t(buffer.bottom));
    LayerRect within = seen_from(at, parent_bounds);
    if (!n.crop.empty()) within = within & n.crop;
    r.placement = parent * at;
    r.bounds = n.queue ? buffer & within : within;
  };
  std::map<int32_t, Resolved> resolved;
  std::function<const Resolved&(int32_t, int)> resolve = [&](int32_t id, int depth) -> const Resolved& {
    auto done = resolved.find(id);
    if (done != resolved.end()) return done->second;
    Resolved r;
    const Node& n = nodes.at(id);
    if (n.parent == 0) {
      r.on_screen = !n.offscreen;
      r.visible = r.on_screen && !n.hidden;
      r.alpha = n.alpha;
      place(r, n, Placement{}, LayerRect{-far_x, -far_y, far_x, far_y});
    } else if (nodes.count(n.parent) && depth < 64) {  // a parent gone takes its children off screen
      const Resolved& p = resolve(n.parent, depth + 1);
      r.on_screen = p.on_screen;
      r.visible = p.visible && !n.hidden;
      r.alpha = p.alpha * n.alpha;
      place(r, n, p.placement, p.bounds);
    }
    return resolved[id] = r;
  };
  std::map<int32_t, std::vector<int32_t>> children;  // drawing order, 0 for the roots
  for (const auto& [id, n] : nodes) {
    if (!resolve(id, 0).on_screen) continue;
    int32_t under = n.parent;
    if (n.relative_to != 0 && nodes.count(n.relative_to) && resolve(n.relative_to, 0).on_screen) under = n.relative_to;
    children[under].push_back(id);
  }
  for (auto& [under, list] : children) {
    std::stable_sort(list.begin(), list.end(), [&](int32_t a, int32_t b) {
      const Node &na = nodes.at(a), &nb = nodes.at(b);
      return na.z != nb.z ? na.z < nb.z : a < b;
    });
  }

  std::vector<DrawItem> items;
  std::set<int32_t> visited;  // relative layers can loop
  std::function<void(int32_t)> visit = [&](int32_t id) {
    if (!visited.insert(id).second) return;
    const Node& n = nodes.at(id);
    auto kids = children.find(id);
    const Resolved& r = resolved.at(id);
    const bool shows = r.visible && r.alpha > 0 && !r.bounds.empty();
    DrawItem item;
    item.id = id;
    item.name = n.name;
    item.placement = r.placement, item.bounds = r.bounds;
    // The background is a color layer of its own, under everything else of this one (LayerLifecycleManager).
    if (shows && n.background[3] > 0) {
      DrawItem under_it = item;
      under_it.name += "BackgroundColorLayer";
      under_it.alpha = std::min(r.alpha * n.background[3], 1.0f);
      std::copy(n.background, n.background + 3, under_it.color);
      items.push_back(std::move(under_it));
    }
    if (kids != children.end()) {
      for (int32_t c : kids->second) if (nodes.at(c).z < 0) visit(c);
    }
    bool drawn = n.queue || (n.effect && n.has_color);
    if (shows && drawn) {
      item.alpha = std::min(r.alpha, 1.0f);
      item.queue = n.queue;
      item.frame_number = n.frame_number;
      item.width = n.width, item.height = n.height;
      std::copy(n.color, n.color + 3, item.color);
      if (n.queue) {
        item.crop = n.buffer_crop & LayerRect{0, 0, float(n.width), float(n.height)};
        item.transform = n.transform, item.opaque = n.opaque, item.data_space = n.data_space;
      }
      item.transparent = n.transparent;
      items.push_back(std::move(item));
    }
    if (kids != children.end()) {
      for (int32_t c : kids->second) if (nodes.at(c).z >= 0) visit(c);
    }
  };
  if (auto roots = children.find(0); roots != children.end()) {
    for (int32_t id : roots->second) visit(id);
  }
  return items;
}

SkMatrix matrix_of(const Placement& p) { return SkMatrix::MakeAll(p.dsdx, p.dtdy, p.x, p.dtdx, p.dsdy, p.y, 0, 0, 1); }
SkRect rect_of(const LayerRect& r) { return SkRect::MakeLTRB(r.left, r.top, r.right, r.bottom); }

// Where a point of a buffer's `part` is in its layer: mirrored, then turned a quarter clockwise, over the whole of it.
SkMatrix buffer_matrix(const DrawItem& item, const LayerRect& part) {
  const float w = part.width(), h = part.height();
  SkMatrix m = SkMatrix::Translate(-part.left, -part.top);
  if (item.transform & kFlipH) m.postConcat(SkMatrix::MakeAll(-1, 0, w, 0, 1, 0, 0, 0, 1));
  if (item.transform & kFlipV) m.postConcat(SkMatrix::MakeAll(1, 0, 0, 0, -1, h, 0, 0, 1));
  const bool turned = (item.transform & kRot90) != 0;
  if (turned) m.postConcat(SkMatrix::MakeAll(0, -1, h, 1, 0, 0, 0, 0, 1));
  m.postScale(float(item.shown_width()) / (turned ? h : w), float(item.shown_height()) / (turned ? w : h));
  return m;
}

// A matrix that leaves each pixel a pixel: there is nothing to filter.
bool keeps_pixels(const SkMatrix& m) {
  const auto unit = [](float a, float b) { return std::fabs(a) == 1 && b == 0; };
  return (unit(m.getScaleX(), m.getSkewX()) && unit(m.getScaleY(), m.getSkewY())) ||
         (unit(m.getSkewX(), m.getScaleX()) && unit(m.getSkewY(), m.getScaleY()));
}

// The rectangle a buffer is stretched over, when that is one of whole pixels no larger than twice the
// display; nothing for one that is only moved, turned, mirrored or set between pixels.
std::optional<SkIRect> stretched_to(const Placement& p, int32_t width, int32_t height) {
  if (p.moves_only() || p.dtdx != 0 || p.dtdy != 0 || p.dsdx <= 0 || p.dsdy <= 0) return std::nullopt;
  const float edges[] = {p.x, p.y, p.x + p.dsdx * float(width), p.y + p.dsdy * float(height)};
  int32_t whole[4];
  for (int i = 0; i < 4; ++i) {
    if (!(std::fabs(edges[i]) < 32768)) return std::nullopt;
    whole[i] = int32_t(std::lround(edges[i]));
    if (std::fabs(edges[i] - float(whole[i])) > 0.02f) return std::nullopt;
  }
  const SkIRect to = SkIRect::MakeLTRB(whole[0], whole[1], whole[2], whole[3]);
  if (to.isEmpty() || to.width() > 2 * display_width() || to.height() > 2 * display_height()) return std::nullopt;
  return to;
}

// What was last presented: a display that does not change is not presented
// again.
std::mutex presented_lock;
std::vector<DrawItem>& presented_items = *new std::vector<DrawItem>;  // never destroyed
int64_t presented_frames = 0;

// Composes the layer tree into a frame for the host's listener when what
// shows changed: a buffer posted on a layer in the tree, or a transaction.
void present_display() {
  auto listener = frame_listener();
  if (!listener) return;
  // One presentation at a time, from the snapshot of the layers to the listener: two threads
  // composing at once would hand over their frames in either order, an older one last.
  static auto& composed = *new PixelBufferPool;  // never destroyed
  std::lock_guard<std::mutex> one_at_a_time(presenting);
  std::vector<DrawItem> items = layers_to_draw();
  PostedFrame frame;
  {
    std::lock_guard<std::mutex> guard(presented_lock);
    if (items == presented_items) return;
    presented_items = items;
    frame.frame_number = ++presented_frames;
  }
  if (log::enabled(log::Level::Debug)) {
    std::string d = "image " + std::to_string(frame.frame_number) + " :";
    for (const auto& item : items) {
      const Placement& at = item.placement;
      d += " [" + item.name + " " + std::to_string(int(at.x)) + "," + std::to_string(int(at.y)) + " " +
           (item.queue ? std::to_string(item.width) + "x" + std::to_string(item.height) : std::string("couleur")) +
           (at.moves_only() ? "" : " échelle " + std::to_string(at.dsdx) + "x" + std::to_string(at.dsdy)) +
           " alpha " + std::to_string(item.alpha) + "]";
    }
    log::debug("compositeur", d);
  }
  const int32_t display_w = display_width(), display_h = display_height();
  frame.width = display_w;
  frame.height = display_h;
  // A single buffer that covers the display is presented as it is.
  if (items.size() == 1 && items[0].queue && items[0].placement == Placement{} && items[0].alpha >= 1 &&
      items[0].whole()) {
    auto& q = items[0].queue;
    std::lock_guard<std::mutex> guard(q->lock);
    if (q->width == display_w && q->height == display_h && q->image()) {
      frame.opaque = items[0].opaque || opaque_format(q->format);
      std::shared_ptr<PixelBuffer> copy = composed.take(size_t(display_w) * size_t(display_h));
      std::memcpy(copy->data.data(), q->image(), copy->data.size() * 4);
      frame.pixels = {copy, &copy->data};
      frame.layer_id = items[0].id;
      frame.layer_name = items[0].name;
      (*listener)(frame);
      return;
    }
  }
  std::shared_ptr<PixelBuffer> pixels = composed.take(size_t(display_w) * size_t(display_h));
  SkBitmap bitmap;
  bitmap.installPixels(SkImageInfo::Make(display_w, display_h, kN32_SkColorType, kPremul_SkAlphaType,
                                         SkColorSpace::MakeSRGB()),
                       pixels->data.data(), size_t(display_w) * 4);
  SkCanvas canvas(bitmap);
  canvas.clear(SK_ColorBLACK);
  for (const auto& item : items) {
    SkPaint paint;
    paint.setAlphaf(item.alpha);
    if (!item.queue) {
      paint.setColor4f(SkColor4f{item.color[0], item.color[1], item.color[2], item.alpha}, nullptr);
      canvas.save();
      canvas.concat(matrix_of(item.placement));
      canvas.drawRect(rect_of(item.bounds), paint);
      canvas.restore();
      continue;
    }
    std::lock_guard<std::mutex> guard(item.queue->lock);
    const BufferQueue& q = *item.queue;
    const uint32_t* image_pixels = q.image();
    if (!image_pixels) continue;
    const bool opaque = item.opaque || opaque_format(q.format);
    int32_t width = q.width, height = q.height;
    if (width != item.width || height != item.height) continue;  // another buffer since: the next image shows it
    Placement at = item.placement;
    std::shared_ptr<PixelBuffer> wide;  // until it is drawn
    // An opaque buffer stretched over whole pixels, as each picture of a video or of a game that draws
    // at its own size: Skia's raster scaler takes tens of milliseconds for a full display.
    if (const auto to = stretched_to(at, width, height); to && opaque && item.alpha >= 1 && item.whole()) {
      static auto& stretched = *new PixelBufferPool;  // never destroyed; with `presenting`
      wide = stretched.take(size_t(to->width()) * size_t(to->height()));
      fit_picture(image_pixels, width, height, 0, false, wide->data.data(), to->width(), to->height());
      image_pixels = wide->data.data();
      width = to->width(), height = to->height();
      at = Placement{1, 0, 0, 1, float(to->left()), float(to->top())};
    }
    SkPixmap pixmap(SkImageInfo::Make(width, height, kN32_SkColorType, opaque ? kOpaque_SkAlphaType : kPremul_SkAlphaType,
                                      color_space_of(item.data_space)),
                    image_pixels, size_t(width) * 4);
    // Drawn at once on this raster canvas, while the queue is locked. The layer's transparent
    // region hint (a SurfaceView's hole in its window) is left out, as SurfaceFlinger leaves it.
    if (sk_sp<SkImage> image = SkImages::RasterFromPixmap(pixmap, nullptr, nullptr)) {
      canvas.save();
      canvas.concat(matrix_of(item.placement));
      for (size_t i = 0; i + 3 < item.transparent.size(); i += 4) {
        SkRect hole = SkRect::MakeLTRB(float(int32_t(item.transparent[i])), float(int32_t(item.transparent[i + 1])),
                                       float(int32_t(item.transparent[i + 2])), float(int32_t(item.transparent[i + 3])));
        canvas.clipRect(hole, SkClipOp::kDifference);
      }
      if (!item.unbounded()) canvas.clipRect(rect_of(item.bounds));
      canvas.setMatrix(matrix_of(at));
      const LayerRect all{0, 0, float(width), float(height)}, part = item.crop.empty() ? all : item.crop;
      if (!item.crop.empty() || item.transform != 0) canvas.concat(buffer_matrix(item, part));
      const SkSamplingOptions sampling(keeps_pixels(canvas.getTotalMatrix()) ? SkFilterMode::kNearest : SkFilterMode::kLinear);
      canvas.drawImageRect(image, rect_of(part), rect_of(part), sampling, &paint, SkCanvas::kStrict_SrcRectConstraint);
      canvas.restore();
    }
  }
  frame.opaque = true;
  frame.pixels = {pixels, &pixels->data};
  frame.layer_name = "composited";
  (*listener)(frame);
}

// BLASTBufferQueue::update.
void update_queue(BufferQueue& q, const std::shared_ptr<Layer>& l, int32_t width, int32_t height, int32_t format) {
  {
    std::lock_guard<std::mutex> guard(q.lock);
    q.layer = l;
    q.format = format;
    if (q.width != width || q.height != height) {
      q.width = width, q.height = height;
      // A new buffer: a canvas still drawing keeps the old one.
      q.pixels = std::make_shared<PixelBuffer>(PixelBuffer{std::vector<uint32_t>(size_t(width) * size_t(height), 0)});
      q.has_frame = false;
    }
  }
  std::lock_guard<std::mutex> guard(l->lock);
  l->buffer_width = width, l->buffer_height = height;
}

// The buffer queue a SurfaceControl makes for the Surface asked of it (SurfaceControl::generateSurfaceLocked), on a layer
// of its own under the control's: it lives as long as the control, by whose handle it is known.
std::mutex control_queues_lock;
std::map<int64_t, std::shared_ptr<BufferQueue>>& control_queues() {
  static auto* m = new std::map<int64_t, std::shared_ptr<BufferQueue>>;  // never destroyed
  return *m;
}

std::shared_ptr<BufferQueue> control_queue(int64_t control, const std::shared_ptr<Layer>& l) {
  constexpr int32_t kOpaque = 0x400, kCursorWindow = 0x2000;  // ISurfaceComposerClient
  std::lock_guard<std::mutex> guard(control_queues_lock);
  auto& q = control_queues()[control];
  if (q) return q;
  q = std::make_shared<BufferQueue>();
  int32_t width, height, format, flags;
  {
    std::lock_guard<std::mutex> lguard(l->lock);
    q->name = "[BBQ] " + l->name;
    width = std::clamp(l->width, 0, 16384), height = std::clamp(l->height, 0, 16384), format = l->format;
    flags = l->create_flags & (kOpaque | kCursorWindow);
  }
  update_queue(*q, held_here(create_layer(q->name, 0, 0, format, flags, l->id)), width, height, format);
  std::lock_guard<std::mutex> aguard(active_buffer_queues_lock);
  active_buffer_queues.push_back(q);
  return q;
}

// SurfaceControl::updateDefaultBufferSize.
void resize_control_queue(int64_t control, int32_t width, int32_t height) {
  std::shared_ptr<BufferQueue> q;
  {
    std::lock_guard<std::mutex> guard(control_queues_lock);
    if (auto it = control_queues().find(control); it != control_queues().end()) q = it->second;
  }
  if (!q || width < 0 || height < 0 || width > 16384 || height > 16384) return;
  std::shared_ptr<Layer> l;
  int32_t format;
  {
    std::lock_guard<std::mutex> guard(q->lock);
    l = q->layer, format = q->format;
  }
  if (l) update_queue(*q, l, width, height, format);
}

void drop_control_queue(int64_t control) {
  std::shared_ptr<BufferQueue> gone;  // destroyed without the lock
  std::lock_guard<std::mutex> guard(control_queues_lock);
  if (auto it = control_queues().find(control); it != control_queues().end()) {
    gone = std::move(it->second);
    control_queues().erase(it);
  }
}

void register_buffer_queue(rt::NativeRegistry& r) {
  const char* bq = "Landroid/graphics/BLASTBufferQueue;";
  r.bind(bq, "nativeCreate", "(Ljava/lang/String;Z)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto q = std::make_shared<BufferQueue>();
    if (a.h(0) != kNull) q->name = rt.string_utf8(a.h(0));
    {
      std::lock_guard<std::mutex> guard(active_buffer_queues_lock);
      active_buffer_queues.push_back(q);
    }
    return rt::ret_long(queues().add(std::move(q)));
  }, S::kPartial, "tampon logiciel unique ; présentation à l'écran en J8");
  r.bind(bq, "nativeDestroy", "(J)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    auto q = queues().get(a.i64(0));
    if (q) {
      std::lock_guard<std::mutex> guard(active_buffer_queues_lock);
      active_buffer_queues.erase(
          std::remove_if(active_buffer_queues.begin(), active_buffer_queues.end(),
                         [&](const std::weak_ptr<BufferQueue>& wp) {
                           auto sp = wp.lock();
                           return !sp || sp == q;
                         }),
          active_buffer_queues.end());
    }
    queues().remove(a.i64(0));
    return 0;
  });
  // update(SurfaceControl, width, height, format): a new size drops the
  // frame kept for copy-back.
  r.bind(bq, "nativeUpdate", "(JJJJI)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto q = queue(rt, a.i64(0));
    auto l = layer(rt, a.i64(2));
    int64_t w = a.i64(4), h = a.i64(6);
    if (w < 0 || h < 0 || w > 16384 || h > 16384) rt.throw_new("Ljava/lang/IllegalArgumentException;", "taille de tampon");
    update_queue(*q, l, int32_t(w), int32_t(h), a.i32(8));
    return 0;
  });
  r.bind(bq, "nativeGetSurface", "(JZ)Landroid/view/Surface;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto s = std::make_shared<NativeSurface>();
    s->queue = queue(rt, a.i64(0));
    int64_t h = surfaces().add(std::move(s));
    return rt::ret_obj(construct(rt, "Landroid/view/Surface;", "(J)V", {uint32_t(uint64_t(h)), uint32_t(uint64_t(h) >> 32)}));
  });
  r.bind(bq, "nativeIsSameSurfaceControl", "(JJ)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto q = queue(rt, a.i64(0));
    auto l = layer(rt, a.i64(2));
    std::lock_guard<std::mutex> guard(q->lock);
    return rt::ret_bool(q->layer == l);
  });
  r.bind(bq, "nativeGetLastAcquiredFrameNum", "(J)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto q = queue(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(q->lock);
    return rt::ret_long(q->frame_number);
  });
  // The transaction joins the next frame's.
  r.bind(bq, "nativeMergeWithNextTransaction", "(JJJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto q = queue(rt, a.i64(0));
    auto t = transaction(rt, a.i64(2));
    std::scoped_lock guard(q->lock, t->lock);
    for (auto& op : t->ops) q->next_frame_ops.push_back(std::move(op));
    t->ops.clear();
    q->next_frame_callbacks.take(t->callbacks);
    return 0;
  });
  // Frames are acquired as they are posted: nothing waits for a frame number.
  r.bind(bq, "nativeApplyPendingTransactions", "(JJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    queue(rt, a.i64(0));
    return 0;
  });
  for (const char* name : {"nativeStopContinuousSyncTransaction", "nativeClearSyncTransaction"}) {
    r.bind(bq, name, "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
      queue(rt, a.i64(0));
      return 0;
    });
  }
  // Callbacks of a compositor that is not there: never called.
  r.bind(bq, "nativeSetTransactionHangCallback", "(JLandroid/gui/ITransactionHangCallback;)V",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           queue(rt, a.i64(0));
           return 0;
         }, S::kPartial, "jamais rappelé : pas de compositeur");
  r.bind(bq, "nativeSetWaitForBufferReleaseCallback",
         "(JLandroid/graphics/BLASTBufferQueue$WaitForBufferReleaseCallback;)V",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           queue(rt, a.i64(0));
           return 0;
         }, S::kPartial, "jamais rappelé : un tampon toujours libre");
  r.bind(bq, "nativeSetApplyToken", "(JLandroid/os/IBinder;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    queue(rt, a.i64(0));
    return 0;
  });

  const char* sf = "Landroid/view/Surface;";
  auto with_surface = [](auto fn) {
    return [fn](Runtime& rt, NativeArgs& a) -> uint64_t { return fn(rt, surfaces().get(a.i64(0)), a); };
  };
  // Surface.copyFrom(BLASTBufferQueue) (android_view_Surface.cpp): the same surface when it
  // already draws into this queue, else a new one of the queue (BLASTBufferQueue::getSurface).
  r.bind(sf, "nativeGetFromBlastBufferQueue", "(JJ)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto q = queue(rt, a.i64(2));
    if (auto self = surfaces().get(a.i64(0)); self && self->queue == q) return rt::ret_long(a.i64(0));
    auto s = std::make_shared<NativeSurface>();
    s->queue = std::move(q);
    return rt::ret_long(surfaces().add(std::move(s)));
  });
  // new Surface(SurfaceControl) and Surface.copyFrom(SurfaceControl).
  r.bind(sf, "nativeGetFromSurfaceControl", "(JJ)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto q = control_queue(a.i64(2), layer(rt, a.i64(2)));
    if (auto self = surfaces().get(a.i64(0)); self && self->queue == q) return rt::ret_long(a.i64(0));
    auto s = std::make_shared<NativeSurface>();
    s->queue = std::move(q);
    return rt::ret_long(surfaces().add(std::move(s)));
  });
  r.bind(sf, "nativeCreateFromSurfaceControl", "(J)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto s = std::make_shared<NativeSurface>();
    s->queue = control_queue(a.i64(0), layer(rt, a.i64(0)));
    return rt::ret_long(surfaces().add(std::move(s)));
  });
  // Surface.destroy(), before the release: a surface here has nothing of its layer beyond its queue.
  r.bind(sf, "nativeDestroy", "(J)V", with_surface([](Runtime&, std::shared_ptr<NativeSurface>, NativeArgs&) -> uint64_t { return 0; }));
  // BufferQueueProducer::disconnect(AllLocal): no error, whoever is connected or nobody.
  r.bind(sf, "nativeForceScopedDisconnect", "(J)I",
         with_surface([](Runtime&, std::shared_ptr<NativeSurface>, NativeArgs&) { return rt::ret_int(0); }), S::kPartial,
         "une file ne retient pas quel producteur y est connecté");
  // The queue's buffer is allocated with its size.
  r.bind(sf, "nativeAllocateBuffers", "(J)V", with_surface([](Runtime&, std::shared_ptr<NativeSurface>, NativeArgs&) -> uint64_t { return 0; }));
  r.bind(sf, "nativeSetProducerThrottlingEnabled", "(JZ)I", with_surface([](Runtime&, std::shared_ptr<NativeSurface> s, NativeArgs& a) {
    if (!s || !s->queue) return rt::ret_int(-19);  // NO_INIT
    std::lock_guard<std::mutex> guard(s->queue->lock);
    s->queue->throttled = a.z(2);
    return rt::ret_int(0);
  }), S::kPartial, "une image postée est prise aussitôt : aucun producteur n'attend");
  r.bind(sf, "nativeIsProducerThrottlingEnabled", "(J)I", with_surface([](Runtime&, std::shared_ptr<NativeSurface> s, NativeArgs&) {
    if (!s || !s->queue) return rt::ret_int(-19);
    std::lock_guard<std::mutex> guard(s->queue->lock);
    return rt::ret_int(s->queue->throttled);
  }));
  // One buffer shared by both ends is what a queue has here; it is shown at each post.
  for (const char* name : {"nativeSetSharedBufferModeEnabled", "nativeSetAutoRefreshEnabled"}) {
    r.bind(sf, name, "(JZ)I", with_surface([](Runtime&, std::shared_ptr<NativeSurface> s, NativeArgs&) {
      return rt::ret_int(s && s->queue ? 0 : -19);
    }), S::kPartial, "l'image n'est montrée qu'une fois postée");
  }
  // new Surface(SurfaceTexture).
  r.bind(sf, "nativeCreateFromSurfaceTexture", "(Landroid/graphics/SurfaceTexture;)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const int64_t surface = another_native_surface(surface_texture_producer(rt, a.h(0)));
    if (!surface) rt.throw_new("Ljava/lang/IllegalArgumentException;", "SurfaceTexture has already been released");
    return rt::ret_long(surface);
  });
  r.bind(sf, "nativeRelease", "(J)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    surfaces().remove(a.i64(0));
    return 0;
  });
  r.bind(sf, "nativeIsValid", "(J)Z", with_surface([](Runtime&, std::shared_ptr<NativeSurface> s, NativeArgs&) {
    return rt::ret_bool(s && s->queue);
  }));
  r.bind(sf, "nativeGetWidth", "(J)I", with_surface([](Runtime&, std::shared_ptr<NativeSurface> s, NativeArgs&) {
    if (!s || !s->queue) return rt::ret_int(0);
    std::lock_guard<std::mutex> guard(s->queue->lock);
    s->queue->follow_consumer();
    return rt::ret_int(s->queue->width);
  }));
  r.bind(sf, "nativeGetHeight", "(J)I", with_surface([](Runtime&, std::shared_ptr<NativeSurface> s, NativeArgs&) {
    if (!s || !s->queue) return rt::ret_int(0);
    std::lock_guard<std::mutex> guard(s->queue->lock);
    s->queue->follow_consumer();
    return rt::ret_int(s->queue->height);
  }));
  r.bind(sf, "nativeGetNextFrameNumber", "(J)J", with_surface([](Runtime&, std::shared_ptr<NativeSurface> s, NativeArgs&) {
    if (!s || !s->queue) return rt::ret_long(0);
    std::lock_guard<std::mutex> guard(s->queue->lock);
    return rt::ret_long(s->queue->frame_number + 1);
  }));
  // Surface::setFrameRate: BAD_VALUE for what ValidateFrameRate refuses. A hint for the display's mode, which is
  // the only one here.
  r.bind(sf, "nativeSetFrameRate", "(JFII)I", with_surface([](Runtime&, std::shared_ptr<NativeSurface> s, NativeArgs& a) {
    if (!s || !s->queue) return rt::ret_int(-19);  // NO_INIT
    return rt::ret_int(valid_frame_rate(a.f32(2), a.i32(3), a.i32(4)) ? 0 : -22);
  }), S::kPartial, "un seul mode d'affichage : la fréquence demandée est vérifiée puis ignorée");
  // Surface::setScalingMode: kept with the buffers, for a buffer that is not of the layer's size. A queue here has
  // always its layer's size.
  r.bind(sf, "nativeSetScalingMode", "(JI)I", [](Runtime&, NativeArgs& a) -> uint64_t {
    return rt::ret_int(a.i32(2) >= 0 && a.i32(2) <= 3 ? 0 : -22);
  }, S::kPartial, "un tampon a toujours la taille de sa couche : le mode est vérifié puis ignoré");
  // The consumer takes each frame as it is posted.
  r.bind(sf, "nativeIsConsumerRunningBehind", "(J)Z", with_surface([](Runtime& rt, std::shared_ptr<NativeSurface> s, NativeArgs&) {
    if (!s || !s->queue) rt.throw_new("Ljava/lang/IllegalArgumentException;");
    return rt::ret_bool(false);
  }));
  // Surface::lock: the dirty rectangle within the buffer, the whole buffer
  // when no frame of this size can be copied back; the canvas draws into
  // the buffer, clipped to it.
  r.bind(sf, "nativeLockCanvas", "(JLandroid/graphics/Canvas;Landroid/graphics/Rect;)J",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           auto s = surfaces().get(a.i64(0));
           if (!s || !s->queue) rt.throw_new("Ljava/lang/IllegalArgumentException;", "");
           Handle dirty_rect = a.h(3);
           int32_t width, height, format;
           bool has_frame, live;
           PixelTarget target;
           {
             std::lock_guard<std::mutex> guard(s->queue->lock);
             live = s->queue->follow_consumer();
             width = s->queue->width, height = s->queue->height, format = s->queue->format;
             has_frame = s->queue->has_frame;
             target.pixels = s->queue->pixels;
           }
           if (!live) rt.throw_new("Ljava/lang/IllegalArgumentException;");
           target.width = width;
           target.height = height;
           target.opaque = opaque_format(format);
           {
             std::lock_guard<std::mutex> guard(s->lock);
             if (s->locked) rt.throw_new("Ljava/lang/IllegalArgumentException;", "surface déjà verrouillée");
             s->locked = true;
           }
           int32_t dirty[4] = {0, 0, width, height};
           if (dirty_rect != kNull && has_frame) {
             dirty[0] = std::max(0, rect_field(rt, dirty_rect, "left"));
             dirty[1] = std::max(0, rect_field(rt, dirty_rect, "top"));
             dirty[2] = std::min(width, rect_field(rt, dirty_rect, "right"));
             dirty[3] = std::min(height, rect_field(rt, dirty_rect, "bottom"));
             if (dirty[0] >= dirty[2] || dirty[1] >= dirty[3]) dirty[0] = dirty[1] = dirty[2] = dirty[3] = 0;
           }
           canvas_target_surface(rt, a.h(2), target, dirty_rect != kNull ? dirty : nullptr);
           if (dirty_rect != kNull) {
             rt::Object& o = rt.nonnull(dirty_rect, "Rect");
             set_int(o, "left", dirty[0]);
             set_int(o, "top", dirty[1]);
             set_int(o, "right", dirty[2]);
             set_int(o, "bottom", dirty[3]);
           }
           // The same surface with one more reference, released after the post.
           surfaces().retain(a.i64(0));
           return rt::ret_long(a.i64(0));
         });
  r.bind(sf, "nativeUnlockCanvasAndPost", "(JLandroid/graphics/Canvas;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto s = surfaces().get(a.i64(0));
    if (!s || !s->queue) rt.throw_new("Ljava/lang/IllegalArgumentException;", "");
    canvas_target_surface(rt, a.h(2), PixelTarget{}, nullptr);
    {
      std::lock_guard<std::mutex> guard(s->lock);
      if (!s->locked) rt.throw_new("Ljava/lang/IllegalStateException;", "surface non verrouillée");
      s->locked = false;
    }
    if (const auto consumer = s->queue->consumer) {
      if (consumer->paces_producers()) {
        rt.run_blocking([&] {
          while (!consumer->has_room(50'000'000)) {
          }
        });
      }
      QueuedImage image;
      {
        // A copy: the canvas goes on drawing over this image (Surface::lock's copy-back).
        std::lock_guard<std::mutex> guard(s->queue->lock);
        s->queue->frame_number++;
        s->queue->has_frame = true;
        image.pixels = std::make_shared<PixelBuffer>(*s->queue->pixels);
        image.width = s->queue->width, image.height = s->queue->height;
      }
      image.timestamp = clock::monotonic_nanos();
      if (auto listener = consumer->queue_image(std::move(image))) listener(rt);
      return 0;
    }
    std::vector<LayerOp> ops;
    Callbacks callbacks;
    {
      std::lock_guard<std::mutex> guard(s->queue->lock);
      s->queue->frame_number++;
      s->queue->has_frame = true;
      ops.swap(s->queue->next_frame_ops);
      callbacks.take(s->queue->next_frame_callbacks);
    }
    Released released;
    apply_ops(ops, released);
    if (in_child()) send_frame(*s->queue);  // the compositor is the first process's: the changes, then the frame
    present_display();
    finish_native_transaction(std::move(callbacks.native), std::move(callbacks.controls), std::move(released));
    run_callbacks(rt, callbacks);
    return 0;
  }, S::kPartial, "composition logicielle de l'arbre des couches : ni découpe, ni flou");
}

}  // namespace

std::shared_ptr<PixelBuffer> PixelBufferPool::take(size_t pixels) {
  constexpr size_t kKept = 4;  // one drawn into, one shown, one or two still with a slower reader
  std::erase_if(buffers_, [&](const auto& b) { return b->data.size() != pixels; });
  for (const auto& b : buffers_) {
    if (b.use_count() != 1) continue;
    std::atomic_thread_fence(std::memory_order_acquire);  // after what its last holder did
    return b;
  }
  auto b = std::make_shared<PixelBuffer>();
  b->data.resize(pixels);
  if (buffers_.size() < kKept) buffers_.push_back(b);
  return b;
}

bool valid_frame_rate(float rate, int32_t compatibility, int32_t strategy) {
  // DEFAULT, FIXED_SOURCE or AT_LEAST; ONLY_IF_SEAMLESS or ALWAYS.
  return std::isfinite(rate) && rate >= 0 && compatibility >= 0 && compatibility <= 2 && (strategy == 0 || strategy == 1);
}

bool native_surface_size(int64_t handle, int32_t& width, int32_t& height) {
  auto s = surfaces().get(handle);
  if (!s || !s->queue) return false;
  std::lock_guard<std::mutex> guard(s->queue->lock);
  if (s->queue->consumer) {
    if (!s->queue->consumer->default_size(width, height)) return false;
  } else {
    width = s->queue->width, height = s->queue->height;
  }
  return width > 0 && height > 0;
}

bool retain_native_surface(int64_t handle) { return surfaces().retain(handle); }
void release_native_surface(int64_t handle) { surfaces().remove(handle); }

int64_t another_native_surface(int64_t handle) {
  auto s = surfaces().get(handle);
  if (!s || !s->queue) return 0;
  auto other = std::make_shared<NativeSurface>();
  other->queue = s->queue;
  return surfaces().add(std::move(other));
}

int64_t consumer_surface(std::shared_ptr<ImageConsumer> consumer) {
  auto s = std::make_shared<NativeSurface>();
  s->queue = std::make_shared<BufferQueue>();
  s->queue->format = consumer->window_format();
  s->queue->consumer = std::move(consumer);
  return surfaces().add(std::move(s));
}

std::shared_ptr<ImageConsumer> native_surface_consumer(int64_t handle) {
  auto s = surfaces().get(handle);
  return s && s->queue ? s->queue->consumer : nullptr;
}

bool native_surface_defaults(int64_t handle, QueueDefaults& defaults, uint64_t* queue) {
  auto s = surfaces().get(handle);
  if (!s || !s->queue) return false;
  if (queue) *queue = uint64_t(uintptr_t(s->queue.get()));
  std::shared_ptr<ImageConsumer> consumer;
  {
    std::lock_guard<std::mutex> guard(s->queue->lock);
    consumer = s->queue->consumer;
    // A window's (BLASTBufferQueue): GRALLOC_USAGE_HW_COMPOSER | HW_TEXTURE, and two buffers at SurfaceFlinger's.
    if (!consumer) {
      const int32_t format = s->queue->format;  // convertBufferFormat: TRANSLUCENT, TRANSPARENT and OPAQUE are no buffer's
      defaults = {format == -3 || format == -2 ? 1u : format == -1 ? 2u : uint32_t(format), 0, 0x900, 2};
    }
  }
  if (!consumer) return true;
  int32_t width = 0, height = 0;
  if (!consumer->default_size(width, height)) return false;
  defaults = consumer->defaults();
  return true;
}

std::shared_ptr<Transaction> new_transaction() {
  auto t = std::make_shared<Transaction>();
  t->id = next_transaction_id();
  return t;
}

void drop_buffer_change(Transaction& t, int32_t layer) {
  Released released;
  std::vector<LayerOp> dropped;  // what they hold goes without the transaction's lock
  {
    std::lock_guard<std::mutex> guard(t.lock);
    std::erase_if(t.ops, [&](LayerOp& op) {
      if (op.layer != layer || (op.name != kSetBuffer && op.name != kNoBuffer)) return false;
      if (op.buffer && op.buffer->released) released.push_back(op.buffer->released);
      dropped.push_back(std::move(op));
      return true;
    });
  }
  call_back_released(std::move(released));
}

void add_change(Transaction& t, LayerOp op) {
  if (op.name == kSetBuffer || op.name == kNoBuffer) drop_buffer_change(t, op.layer);
  std::lock_guard<std::mutex> guard(t.lock);
  t.ops.push_back(std::move(op));
}

void merge_transaction(Transaction& t, Transaction& other) {
  if (&t == &other) return;
  std::vector<LayerOp> ops;
  Callbacks callbacks;
  {
    std::lock_guard<std::mutex> guard(other.lock);
    ops.swap(other.ops);
    callbacks.take(other.callbacks);
  }
  for (auto& op : ops) add_change(t, std::move(op));
  std::lock_guard<std::mutex> guard(t.lock);
  t.callbacks.take(callbacks);
}

namespace {

// What both forms of apply_transaction do; the Java listeners are left to them.
Callbacks apply_changes(Transaction& t) {
  std::vector<LayerOp> ops;
  Callbacks callbacks;
  {
    std::lock_guard<std::mutex> guard(t.lock);
    ops.swap(t.ops);
    callbacks.take(t.callbacks);
  }
  Released released;
  apply_ops(ops, released);
  present_display();
  finish_native_transaction(std::move(callbacks.native), std::move(callbacks.controls), std::move(released));
  return callbacks;
}

}  // namespace

void apply_transaction(Runtime& rt, Transaction& t) {
  const Callbacks callbacks = apply_changes(t);
  run_callbacks(rt, callbacks);
}

void apply_transaction(Transaction& t) {
  auto callbacks = std::make_unique<Callbacks>(apply_changes(t));
  if (callbacks->committed.empty() && callbacks->completed.empty()) return;
  // One that Java code made (ASurfaceTransaction_fromJava). No C++ exception may cross the native frames that called us.
  try {
    Runtime& rt = native_graphics_runtime();
    rt::NativeAccess access(rt);
    const auto taken = std::move(callbacks);  // its references go with the lock held too
    run_callbacks(rt, *taken);
  } catch (...) {
    log::warn("compositeur", "rappel de transaction interrompu");
  }
}

std::shared_ptr<Layer> create_buffer_layer(std::string name, const Layer& parent) {
  constexpr int32_t kFxBufferState = 0x40000, kRgba8888 = 1;  // ISurfaceComposerClient::eFXSurfaceBufferState
  return held_here(create_layer(std::move(name), 0, 0, kRgba8888, kFxBufferState, parent.id));
}

std::shared_ptr<Layer> layer_of_surface(int64_t surface) {
  auto s = surfaces().get(surface);
  if (!s || !s->queue) return nullptr;
  std::lock_guard<std::mutex> guard(s->queue->lock);
  return s->queue->layer;
}

std::shared_ptr<Layer> layer_of_handle(int64_t surface_control) { return layers().get(surface_control); }
std::shared_ptr<Transaction> transaction_of_handle(int64_t transaction) { return transactions().get(transaction); }

std::function<void(Runtime&)> post_native_surface_frame(int64_t handle, std::shared_ptr<PixelBuffer> pixels,
                                                        int32_t width, int32_t height) {
  auto s = surfaces().get(handle);
  if (!s || !s->queue) return nullptr;
  std::vector<LayerOp> ops;
  auto callbacks = std::make_shared<Callbacks>();
  {
    std::lock_guard<std::mutex> guard(s->queue->lock);
    // A frame of another size than the queue's is dropped, as a buffer of the old size would be.
    if (width != s->queue->width || height != s->queue->height) return nullptr;
    s->queue->pixels = std::move(pixels);
    s->queue->frame_number++;
    s->queue->has_frame = true;
    ops.swap(s->queue->next_frame_ops);
    callbacks->take(s->queue->next_frame_callbacks);
  }
  Released released;
  apply_ops(ops, released);
  if (in_child()) send_frame(*s->queue);
  present_display();
  finish_native_transaction(std::move(callbacks->native), std::move(callbacks->controls), std::move(released));
  if (callbacks->committed.empty() && callbacks->completed.empty()) return nullptr;
  return [callbacks](Runtime& rt) {
    const Callbacks taken = std::move(*callbacks);  // its references go with the lock held too
    run_callbacks(rt, taken);
  };
}

namespace {

// Queues a change of a layer in a transaction (argument 0), the layer
// being argument 2.
void queue_change(Runtime& rt, NativeArgs& a, const char* name, std::vector<uint32_t> values) {
  auto t = transaction(rt, a.i64(0));
  add_change(*t, LayerOp{name, layer(rt, a.i64(2))->id, std::move(values)});
}

// A Transaction setter (J transaction, J layer, then numbers) whose values
// are kept as they are for the compositor.
void bind_layer_property(rt::NativeRegistry& r, const char* cls, const char* name, const char* sig, S status, const char* note) {
  std::string key = name;
  r.bind(cls, name, sig, [key](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::vector<uint32_t> values;
    for (uint32_t i = 4; i < a.count(); ++i) values.push_back(a.raw(i));
    queue_change(rt, a, key.c_str(), values);
    return 0;
  }, status, note);
}


void take_frame(const std::string& m);

// In the first process, a child's message (ADR-012 M2a), on its link's reader thread.
void handle_surface_message(uint32_t from, const std::string& m) {
  if (m.empty()) return;
  size_t at = 1;
  static thread_local std::vector<std::string> buffers;  // kLayerBuffer: of the transaction whose changes come next
  switch (uint8_t(m[0])) {
    case kLayerCreated: {
      uint32_t id, parent, w, h, format, flags;
      std::string name;
      if (!get_u32(m, at, id) || !get_u32(m, at, parent) || !get_u32(m, at, w) || !get_u32(m, at, h) ||
          !get_u32(m, at, format) || !get_u32(m, at, flags) || !get_str(m, at, name)) {
        return;
      }
      auto l = std::make_shared<Layer>();
      l->id = int32_t(id);
      l->name = name;
      l->width = int32_t(w), l->height = int32_t(h), l->format = int32_t(format);
      l->parent = int32_t(parent);
      set_create_flags(*l, int32_t(flags));
      hold_layer(*l, from);
      add_layer(l);
      return;
    }
    case kLayerOps: {
      std::vector<LayerOp> ops;
      if (!get_ops(m, at, ops)) return;
      Released released;
      {
        std::unique_lock<std::mutex> together(presenting, std::defer_lock);
        if (!buffers.empty()) together.lock();
        for (const auto& buffer : buffers) take_frame(buffer);
        buffers.clear();
        apply_ops(ops, released);
      }
      call_back_released(std::move(released));
      present_display();
      return;
    }
    case kLayerBuffer:
      buffers.push_back(m);
      return;
    case kLayerFrame:
      take_frame(m);
      present_display();
      return;
    case kLayerHeld:
    case kLayerReleased: {
      uint32_t id;
      if (!get_u32(m, at, id)) return;
      auto l = layer_by_id(int32_t(id));
      if (!l) return;
      if (uint8_t(m[0]) == kLayerHeld) hold_layer(*l, from);
      else release_layer(*l, from);
      return;
    }
    default:
      return;
  }
}

// A frame that a child wrote for one of its layers.
void take_frame(const std::string& m) {
  size_t at = 1;
  uint32_t id, pixels;
  std::string name;
  if (!get_u32(m, at, id) || !get_u32(m, at, pixels) || !get_str(m, at, name) || pixels == 0 ||
      pixels > 16384u * 16384u) {
    return;
  }
  auto l = layer_by_id(int32_t(id));
  if (!l) return;
  std::shared_ptr<BufferQueue> q;
  {
    std::lock_guard<std::mutex> guard(remote_lock);
    auto& slot = remote_queues()[l->id];
    if (!slot) {
      slot = std::make_shared<BufferQueue>();
      slot->name = l->name;
      slot->layer = l;
      std::lock_guard<std::mutex> aguard(active_buffer_queues_lock);
      active_buffer_queues.push_back(slot);
    }
    q = slot;
  }
  {
    // Composed where the child wrote it: the image stays ours until the next one is read, with
    // this lock held.
    std::lock_guard<std::mutex> guard(q->lock);
    std::unique_ptr<SharedFrameReader> opened;
    if (!q->remote || q->remote->name() != name) {
      opened = SharedFrameReader::open(name, pixels);
      if (!opened) return;  // of a size the child has already left
    }
    SharedFrameReader::Image image;
    if (!(opened ? opened : q->remote)->read(image)) return;
    q->remote_pixels = image.pixels;
    if (opened) q->remote = std::move(opened);
    q->width = int32_t(image.width), q->height = int32_t(image.height), q->format = int32_t(image.format);
    q->has_frame = true;
    q->frame_number++;
  }
}

// A child's link ended: its layers leave the tree, as SurfaceFlinger drops a dead client's.
void forget_child_layers(uint32_t pid) {
  const int32_t base = child_layer_base(pid);
  std::vector<std::shared_ptr<Layer>> gone, others;
  {
    std::lock_guard<std::mutex> guard(layer_ids_lock);
    for (auto it = layer_tree().begin(); it != layer_tree().end();) {
      if ((it->first & ~0xFFFF) != base) {
        others.push_back((it++)->second);
        continue;
      }
      layer_ids().erase(it->first);
      gone.push_back(std::move(it->second));
      it = layer_tree().erase(it);
    }
  }
  drop_layers(gone);
  for (const auto& l : others) {
    {
      std::lock_guard<std::mutex> guard(l->lock);
      auto one = l->holders.find(pid);
      if (one == l->holders.end()) continue;
      one->second = 1;  // all of them
    }
    release_layer(*l, pid);
  }
  present_display();
}

}  // namespace

uint64_t input_channel_connection(Runtime& rt, Handle input_channel) {
  if (input_channel == kNull) return 0;
  auto c = channels().get(long_field(rt, input_channel, "mPtr"));
  return c ? c->connection : 0;
}

void set_frame_listener(std::function<void(const PostedFrame&)> listener) {
  std::lock_guard<std::mutex> one_at_a_time(presenting);  // the former one is not called any more
  std::lock_guard<std::mutex> guard(frame_listener_lock);
  frame_listener_slot() =
      listener ? std::make_shared<std::function<void(const PostedFrame&)>>(std::move(listener)) : nullptr;
}

void surface_message(uint32_t from, const std::string& payload) { handle_surface_message(from, payload); }
void surface_child_died(uint32_t pid) { forget_child_layers(pid); }
void keep_unheld_layers_for(int64_t nanos) { unheld_layer_nanos = nanos; }

void register_framework_surface(rt::NativeRegistry& r) {
  const char* der = "Landroid/view/DisplayEventReceiver;";
  static const int64_t receiver_free = register_free_function([](int64_t h) { receivers().remove(h); });
  r.bind(der, "nativeGetDisplayEventReceiverFinalizer", "()J",
         [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(receiver_free); });
  r.bind(der, "nativeInit", "(Ljava/lang/ref/WeakReference;Ljava/lang/ref/WeakReference;Landroid/os/MessageQueue;IJ)J",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (a.h(0) == kNull || a.h(2) == kNull) rt.throw_npe("DisplayEventReceiver.nativeInit");
           rt::Object& mq = rt.nonnull(a.h(2), "MessageQueue");
           rt::Field* ptr = find_field(mq.klass, "mPtr", "J");
           if (!ptr) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] MessageQueue sans mPtr");
           auto recv = std::make_shared<Receiver>();
           recv->receiver = std::make_shared<rt::GlobalRef>(rt, a.h(0));
           recv->data = std::make_shared<rt::GlobalRef>(rt, a.h(1));
           recv->queue = int64_t(uint64_t(mq.fields.at(ptr->slot)) | (uint64_t(mq.fields.at(ptr->slot + 1)) << 32));
           return rt::ret_long(receivers().add(std::move(recv)));
         }, S::kPartial, "vsync à 60 Hz sur l'horloge monotone, sans écran réel");
  r.bind(der, "nativeScheduleVsync", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int64_t handle = a.i64(0);
    auto recv = receivers().get(handle);
    if (!recv) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] DisplayEventReceiver invalide");
    int64_t queue_ptr;
    {
      std::lock_guard<std::mutex> guard(recv->lock);
      if (recv->scheduled) return 0;
      recv->scheduled = true;
      queue_ptr = recv->queue;
    }
    int64_t next = (aa::clock::monotonic_nanos() / kVsyncPeriod + 1) * kVsyncPeriod;
    post_queue_callback(rt, queue_ptr, next, [handle, next](Runtime& rt2) { deliver_vsync(rt2, handle, next); });
    return 0;
  });
  r.bind(der, "nativeGetLatestVsyncEventData", "(J)Landroid/view/DisplayEventReceiver$VsyncEventData;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           auto recv = receivers().get(a.i64(0));
           if (!recv) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] DisplayEventReceiver invalide");
           int32_t frame;
           {
             std::lock_guard<std::mutex> guard(recv->lock);
             frame = recv->frame;
           }
           rt::GlobalRef data(rt, construct(rt, "Landroid/view/DisplayEventReceiver$VsyncEventData;", "()V", {}));
           fill_vsync_data(rt, data.get(), aa::clock::monotonic_nanos() / kVsyncPeriod * kVsyncPeriod, frame);
           return data.get();
         });

  // InputChannel: a pair whose ends share one token; a dup is the same channel.
  const char* ic = "Landroid/view/InputChannel;";
  static const int64_t channel_free = register_free_function([](int64_t h) { channels().remove(h); });
  r.bind(ic, "nativeGetFinalizer", "()J", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(channel_free); });
  r.bind(ic, "nativeOpenInputChannelPair", "(Ljava/lang/String;)[J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::string name = a.h(0) ? rt.string_utf8(a.h(0)) : "";
    auto server = std::make_shared<Channel>();
    auto client = std::make_shared<Channel>();
    server->name = name + " (server)";
    client->name = name + " (client)";
    client->token = server->token = std::make_shared<rt::GlobalRef>(rt, construct(rt, "Landroid/os/Binder;", "()V", {}));
    client->connection = server->connection = next_connection_id();
    int64_t handles[2] = {channels().add(server), channels().add(client)};
    Handle arr = rt.new_array("[J", 2);
    std::memcpy(rt.array(arr, "long[]").data.data(), handles, sizeof handles);
    return arr;
  }, S::kPartial, "canal logique : les événements viennent du répartiteur d'entrées");
  // Instance natives from here: argument 0 is the InputChannel.
  r.bind(ic, "nativeDup", "(J)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_long(channels().add(channel(rt, a.i64(1))));
  });
  r.bind(ic, "nativeDispose", "(J)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    channels().remove(a.i64(1));
    return 0;
  });
  r.bind(ic, "nativeIsValid", "(J)Z", [](Runtime&, NativeArgs& a) -> uint64_t {
    return rt::ret_bool(channels().get(a.i64(1)) != nullptr);
  });
  r.bind(ic, "nativeGetName", "(J)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto c = channel(rt, a.i64(1));
    std::lock_guard<std::mutex> guard(c->lock);
    return rt.new_string_utf8(c->name);
  });
  r.bind(ic, "nativeGetToken", "(J)Landroid/os/IBinder;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return channel_token(rt, *channel(rt, a.i64(1)));
  });
  // writeToParcel passes mPtr; readFromParcel installs the pointer returned (0: none).
  r.bind(ic, "nativeWriteToParcel", "(Landroid/os/Parcel;J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    Handle parcel_obj = a.h(1);
    int64_t channel_h = a.i64(2);
    if (channel_h == 0 || !channels().get(channel_h)) {
      parcel_write_i32(rt, parcel_obj, 0);
      return 0;
    }
    parcel_write_i32(rt, parcel_obj, 1);
    parcel_write_i64(rt, parcel_obj, channel_h);
    // For another process (ADR-012 M2a): the writer, the channel's name and connection.
    auto c = channels().get(channel_h);
    std::string name;
    uint64_t connection;
    {
      std::lock_guard<std::mutex> guard(c->lock);
      name = c->name;
      connection = c->connection;
    }
    parcel_write_i32(rt, parcel_obj, int32_t(GetCurrentProcessId()));
    parcel_write_string8(rt, parcel_obj, name);
    parcel_write_i64(rt, parcel_obj, int64_t(connection));
    return 0;
  });
  r.bind(ic, "nativeReadFromParcel", "(Landroid/os/Parcel;)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    Handle parcel_obj = a.h(1);
    bool ok = true;
    int32_t init = parcel_read_i32(rt, parcel_obj, &ok);
    if (!ok || !init) return 0;
    int64_t h = parcel_read_i64(rt, parcel_obj, &ok);
    int32_t writer = parcel_read_i32(rt, parcel_obj, &ok);
    std::string name = parcel_read_string8(rt, parcel_obj, &ok);
    int64_t connection = parcel_read_i64(rt, parcel_obj, &ok);
    if (!ok) return 0;
    if (uint32_t(writer) == GetCurrentProcessId()) return rt::ret_long(channels().add(channel(rt, h)));
    // A channel of another process (ADR-012 M2b): its name and connection here; its events come
    // from that process's dispatcher.
    auto c = std::make_shared<Channel>();
    c->name = name;
    c->connection = uint64_t(connection);
    c->owner = uint32_t(writer);
    return rt::ret_long(channels().add(std::move(c)));
  });

  // InputEventReceiver (android_view_InputEventReceiver.cpp): bound to a
  // channel and a Looper, whose thread reads the events the input dispatcher
  // publishes on the channel's connection.
  const char* ier = "Landroid/view/InputEventReceiver;";
  r.bind(ier, "nativeInit", "(Ljava/lang/ref/WeakReference;Landroid/view/InputChannel;Landroid/os/MessageQueue;)J",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (a.h(0) == kNull) rt.throw_npe("receiver");
           if (a.h(1) == kNull) rt.throw_npe("inputChannel");
           if (a.h(2) == kNull) rt.throw_new("Ljava/lang/RuntimeException;", "MessageQueue is not initialized.");
           auto recv = std::make_shared<InputReceiver>();
           recv->channel = channel(rt, long_field(rt, a.h(1), "mPtr"));
           uint64_t connection = recv->channel->connection;
           uint32_t owner = recv->channel->owner;
           int64_t queue_ptr = long_field(rt, a.h(2), "mPtr");
           int64_t handle = input_receivers().add(std::move(recv));
           if (connection != 0) input_receiver_attached(rt, handle, connection, a.h(0), queue_ptr, owner);
           return rt::ret_long(handle);
         }, S::kPartial, "événements du répartiteur d'entrées, sans socket");
  r.bind(ier, "nativeDispose", "(JZ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (input_receivers().remove(a.i64(0))) input_receiver_disposed(rt, a.i64(0));
    return 0;
  });
  // InputConsumer::sendFinishedSignal: the dispatcher learns the outcome.
  r.bind(ier, "nativeFinishInputEvent", "(JIZ)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    input_receiver_finished(a.i64(0), uint32_t(a.i32(2)), a.i32(3) != 0);
    return 0;
  });
  // The frame consumes the batched moves (all of them: no resampling).
  r.bind(ier, "nativeConsumeBatchedInputEvents", "(JJ)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_bool(input_receiver_consume_batch(rt, a.i64(0), a.i64(2)));
  }, S::kPartial, "lot de mouvements consommé en entier, sans rééchantillonnage");
  r.bind(ier, "nativeProbablyHasInput", "(J)Z", [](Runtime&, NativeArgs& a) -> uint64_t {
    return rt::ret_bool(input_receiver_probably_has_input(a.i64(0)));
  });
  r.bind(ier, "nativeDump", "(JLjava/lang/String;)Ljava/lang/String;", [](Runtime& rt, NativeArgs&) -> uint64_t {
    return rt.new_string_utf8("");
  });
  r.bind(ier, "nativeGetToken", "(J)Landroid/os/IBinder;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto recv = input_receivers().get(a.i64(0));
    if (!recv) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] InputEventReceiver invalide");
    return channel_token(rt, *recv->channel);
  });

  register_input_windows(r);
  register_host_notifications(r);
  register_host_clipboard(r);
  register_host_input_method(r);

  const char* sc = "Landroid/view/SurfaceControl;";
  static const int64_t layer_free = register_free_function([](int64_t h) {
    drop_control_queue(h);
    layers().remove(h);
  });
  static const int64_t transaction_free = register_free_function([](int64_t h) { transactions().remove(h); });
  r.bind(sc, "nativeGetNativeSurfaceControlFinalizer", "()J",
         [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(layer_free); });
  r.bind(sc, "nativeGetNativeTransactionFinalizer", "()J",
         [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(transaction_free); });
  // SurfaceComposerClient::createSurface. Android 17 creates a window's layer
  // client side (ViewRootImpl.createSurfaceControl, NOT_ADD_TO_ROOT), then
  // the window manager puts it in the tree under the window's own layer.
  r.bind(sc, "nativeCreate", "(Landroid/view/SurfaceSession;Ljava/lang/String;IIIIJLandroid/os/Parcel;)J",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           const int64_t parent = a.i64(6);
           return rt::ret_long(layers().add(held_here(create_layer(rt.string_utf8(a.h(1)), a.i32(2), a.i32(3), a.i32(4), a.i32(5),
                                                                   parent ? layer(rt, parent)->id : 0))));
         }, S::kPartial, "couche de l'arbre composé en logiciel, sans métadonnées");
  // SurfaceControl and Transaction in a Parcel (ADR-012 M2a): a layer as its id (and name), a
  // transaction as its changes; its listeners stay with the process that added them.
  r.bind(sc, "nativeWriteToParcel", "(JLandroid/os/Parcel;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto l = layer(rt, a.i64(0));
    std::string name;
    {
      std::lock_guard<std::mutex> guard(l->lock);
      name = l->name;
    }
    parcel_write_i32(rt, a.h(2), l->id);
    parcel_write_string8(rt, a.h(2), name);
    return 0;
  });
  r.bind(sc, "nativeReadFromParcel", "(Landroid/os/Parcel;)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    bool ok = true;
    int32_t id = parcel_read_i32(rt, a.h(0), &ok);
    std::string name = parcel_read_string8(rt, a.h(0), &ok);
    if (!ok || id == 0) return rt::ret_long(0);
    auto l = layer_by_id(id);
    if (!l) {  // a layer of the first process seen in a child: known by its id
      l = std::make_shared<Layer>();
      l->id = id;
      l->name = name;
      add_layer(l);
      if (in_child()) {  // another process's: kept while this one has it
        std::string m(1, char(kLayerHeld));
        put_u32(m, uint32_t(id));
        surface_send_to_parent(m);
      }
    }
    return rt::ret_long(layers().add(held_here(std::move(l))));
  });
  r.bind(sc, "nativeWriteTransactionToParcel", "(JLandroid/os/Parcel;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto t = transaction(rt, a.i64(0));
    std::string bytes;
    {
      std::lock_guard<std::mutex> guard(t->lock);
      put_ops(bytes, t->ops);
    }
    parcel_write_byte_vector(rt, a.h(2), std::vector<uint8_t>(bytes.begin(), bytes.end()));
    return 0;
  });
  r.bind(sc, "nativeReadTransactionFromParcel", "(Landroid/os/Parcel;)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    bool ok = true;
    std::vector<uint8_t> raw = parcel_read_byte_vector(rt, a.h(0), &ok);
    auto t = new_transaction();
    std::string bytes(raw.begin(), raw.end());
    size_t at = 0;
    if (ok) get_ops(bytes, at, t->ops);
    return rt::ret_long(transactions().add(std::move(t)));
  });
  r.bind(sc, "nativeCopyFromSurfaceControl", "(J)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_long(layers().add(layer(rt, a.i64(0))));
  });
  r.bind(sc, "nativeGetHandle", "(J)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_long(layer(rt, a.i64(0))->id);
  });
  r.bind(sc, "nativeGetLayerId", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(layer(rt, a.i64(0))->id);
  });
  r.bind(sc, "nativeGetName", "(J)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto l = layer(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(l->lock);
    return rt::ret_obj(rt.new_string_utf8(l->name));
  });
  // A released SurfaceControl (handle 0) is ignored, as android_view_SurfaceControl
  // does: ViewRootImpl sets the hint after releasing a hidden window's surface.
  r.bind(sc, "nativeSetTransformHint", "(JI)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.i64(0) == 0) return 0;
    auto l = layer(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(l->lock);
    l->transform_hint = a.i32(2);
    return 0;
  });
  r.bind(sc, "nativeGetTransformHint", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto l = layer(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(l->lock);
    return rt::ret_int(l->transform_hint);
  });
  r.bind(sc, "nativeUpdateDefaultBufferSize", "(JII)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto l = layer(rt, a.i64(0));
    {
      std::lock_guard<std::mutex> guard(l->lock);
      l->width = l->buffer_width = a.i32(2);
      l->height = l->buffer_height = a.i32(3);
    }
    resize_control_queue(a.i64(0), a.i32(2), a.i32(3));
    return 0;
  });
  r.bind(sc, "nativeCreateTransaction", "()J", [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_long(transactions().add(new_transaction()));
  });
  r.bind(sc, "nativeGetTransactionId", "(J)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_long(transaction(rt, a.i64(0))->id);
  });
  // Transaction-wide hints that only steer SurfaceFlinger's scheduling.
  for (const char* name : {"nativeSetFrameTimelineVsync", "nativeSetDesiredPresentTimeNanos"}) {
    r.bind(sc, name, "(JJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
      transaction(rt, a.i64(0));
      return 0;
    }, S::kPartial, "indication d'ordonnancement du compositeur, sans effet ici");
  }
  r.bind(sc, "nativeSetAnimationTransaction", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    transaction(rt, a.i64(0));
    return 0;
  }, S::kPartial, "indication d'ordonnancement du compositeur, sans effet ici");
  r.bind(sc, "nativeSetPosition", "(JJFF)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    queue_change(rt, a, "nativeSetPosition", {a.raw(4), a.raw(5)});
    return 0;
  });
  r.bind(sc, "nativeSetAlpha", "(JJF)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    queue_change(rt, a, "nativeSetAlpha", {a.raw(4)});
    return 0;
  });
  r.bind(sc, "nativeSetLayer", "(JJI)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    queue_change(rt, a, "nativeSetLayer", {a.raw(4)});
    return 0;
  });
  r.bind(sc, "nativeSetRelativeLayer", "(JJJI)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int32_t relative = layer(rt, a.i64(4))->id;
    queue_change(rt, a, "nativeSetRelativeLayer", {uint32_t(relative), a.raw(6)});
    return 0;
  });
  // A null parent takes the layer out of the tree (Transaction.remove).
  r.bind(sc, "nativeReparent", "(JJJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int32_t parent = a.i64(4) ? layer(rt, a.i64(4))->id : 0;
    queue_change(rt, a, "nativeReparent", {uint32_t(parent)});
    return 0;
  });
  // layer_state_t::eLayerHidden is the bit 0x01 of the flags.
  r.bind(sc, "nativeSetFlags", "(JJII)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    queue_change(rt, a, "nativeSetFlags", {a.raw(4), a.raw(5)});
    return 0;
  });
  // The color of an effect layer, red, green, blue from 0 to 1.
  r.bind(sc, "nativeSetColor", "(JJ[F)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(4) == kNull) rt.throw_npe("color");
    rt::ArrayObject& arr = rt.array(a.h(4), "float[]");
    if (arr.length < 3) rt.throw_new("Ljava/lang/ArrayIndexOutOfBoundsException;", "");
    std::vector<uint32_t> c(3);
    std::memcpy(c.data(), arr.data.data(), 12);
    queue_change(rt, a, "nativeSetColor", std::move(c));
    return 0;
  });
  static const struct {
    const char* name;
    const char* sig;
  } kProperties[] = {
      {"nativeSetBackgroundBlurRadius", "(JJI)V"}, {"nativeSetBackgroundBlurScale", "(JJF)V"},
      {"nativeSetBlurRegions", "(JJ[[FI)V"},
      {"nativeSetBlurThrottlingTargetFps", "(JJI)V"}, {"nativeSetCachingHint", "(JJI)V"}, {"nativeSetCanOccludePresentation", "(JJZ)V"},
      {"nativeSetClientDrawnCornerRadius", "(JJFFFFFFFF)V"}, {"nativeSetColorSpaceAgnostic", "(JJZ)V"},
      {"nativeSetCompositionFilterFlag", "(JJI)V"}, {"nativeSetContentPriority", "(JJI)V"},
      {"nativeSetCornerRadius", "(JJF)V"}, {"nativeSetCornerRadius", "(JJFFFF)V"}, {"nativeSetDefaultFrameRateCompatibility", "(JJI)V"},
      {"nativeSetDesiredHdrHeadroom", "(JJF)V"}, {"nativeSetDesiredMaxHdrHeadroom", "(JJF)V"},
      {"nativeSetDimmingEnabled", "(JJZ)V"},
      {"nativeSetDropInputMode", "(JJI)V"}, {"nativeSetEdgeExtensionEffect", "(JJZZZZ)V"},
      {"nativeSetExtendedRangeBrightness", "(JJFF)V"}, {"nativeSetFixedTransformHint", "(JJI)V"},
      {"nativeSetFrameRate", "(JJFII)V"}, {"nativeSetFrameRateCategory", "(JJIZ)V"},
      {"nativeSetFrameRateSelectionPriority", "(JJI)V"}, {"nativeSetFrameRateSelectionStrategy", "(JJI)V"},
      {"nativeSetLayerStack", "(JJI)V"}, {"nativeSetPictureProfileId", "(JJJ)V"},
      {"nativeSetShadowRadius", "(JJF)V"},
      {"nativeSetStretchEffect", "(JJFFFFFFFFFF)V"}, {"nativeSetSystemContentPriority", "(JJI)V"},
      {"nativeSetTrustedOverlay", "(JJI)V"}, {"nativeToggleRoundedCornerOpt", "(JJZ)V"},
  };
  for (const auto& p : kProperties) bind_layer_property(r, sc, p.name, p.sig, S::kPartial, "état de couche logique, sans effet sur l'image");
  // Those the compositor follows.
  for (const auto& p : std::initializer_list<std::pair<const char*, const char*>>{
           {"nativeSetBufferTransform", "(JJI)V"}, {"nativeSetCrop", "(JJFFFF)V"}, {"nativeSetDataSpace", "(JJI)V"},
           {"nativeSetDestinationFrame", "(JJIIII)V"}, {"nativeSetMatrix", "(JJFFFF)V"}, {"nativeSetScale", "(JJFF)V"},
           {"nativeSetWindowCrop", "(JJIIII)V"}}) {
    bind_layer_property(r, sc, p.first, p.second, S::kSupported, "");
  }
  // Transaction.setBuffer. The fence is one of ours, always signaled; the release callback gets such a fence too.
  r.bind(sc, "nativeSetBuffer", "(JJLandroid/hardware/HardwareBuffer;JLjava/util/function/Consumer;)V",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           auto t = transaction(rt, a.i64(0));
           const int32_t id = layer(rt, a.i64(2))->id;
           auto buffer = a.h(4) == kNull ? nullptr : buffer_of(rt, a.h(4));
           if (!buffer) {
             add_change(*t, LayerOp{kNoBuffer, id, {}});
             return 0;
           }
           auto given = std::make_shared<LayerBuffer>();
           given->buffer = std::move(buffer);
           if (const Handle callback = a.h(7); callback != kNull) {
             // Called, and let go of, on the thread of the callbacks.
             std::shared_ptr<rt::GlobalRef> held(new rt::GlobalRef(rt, callback), [&rt](rt::GlobalRef* one) {
               rt::NativeAccess access(rt);
               delete one;
             });
             given->released = [&rt, held = std::move(held)] {
               try {
                 rt::NativeAccess access(rt);
                 auto f = std::make_shared<Fence>();
                 f->signal_time = clock::monotonic_nanos();
                 const int64_t fence = fences().add(std::move(f));
                 rt.call_static("Landroid/view/SurfaceControl;", "invokeReleaseCallback", "(Ljava/util/function/Consumer;J)V",
                                {held->get(), uint32_t(uint64_t(fence)), uint32_t(uint64_t(fence) >> 32)});
               } catch (...) {
                 log::warn("compositeur", "rappel de libération de tampon interrompu");
               }
             };
           }
           add_change(*t, LayerOp{kSetBuffer, id, {}, std::move(given)});
           return 0;
         });
  r.bind(sc, "nativeUnsetBuffer", "(JJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    drop_buffer_change(*transaction(rt, a.i64(0)), layer(rt, a.i64(2))->id);
    return 0;
  });
  // Transaction::setGeometry, older than the buffer's own properties: a crop of the layer, a matrix and a position. The
  // orientation is a NATIVE_WINDOW_TRANSFORM_*.
  r.bind(sc, "nativeSetGeometry", "(JJLandroid/graphics/Rect;Landroid/graphics/Rect;J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    struct Box {
      int32_t left = 0, top = 0, right = -1, bottom = -1;  // Rect::makeInvalid
      int32_t width() const { return right - left; }
      int32_t height() const { return bottom - top; }
    };
    const auto read = [&](Handle rect) {
      return rect == kNull ? Box{} : Box{rect_field(rt, rect, "left"), rect_field(rt, rect, "top"), rect_field(rt, rect, "right"),
                                         rect_field(rt, rect, "bottom")};
    };
    const Box from = read(a.h(4)), to = read(a.h(5));
    const float scale_x = from.width() < 0 ? 1.0f : float(to.width()) / float(from.width());
    const float scale_y = from.height() < 0 ? 1.0f : float(to.height()) / float(from.height());
    int32_t x = to.left, y = to.top;
    std::array<float, 4> m{scale_x, 0, 0, scale_y};
    switch (int32_t(a.i64(6))) {
      case kFlipH: m = {-scale_x, 0, 0, scale_y}, x += from.width(); break;
      case kFlipV: m = {scale_x, 0, 0, -scale_y}, y += from.height(); break;
      case kRot90: m = {0, -scale_y, scale_x, 0}, x += from.height(); break;
      case kFlipH | kFlipV: m = {-scale_x, 0, 0, -scale_y}, x += from.width(), y += from.height(); break;
      case kFlipH | kFlipV | kRot90: m = {0, scale_y, -scale_x, 0}, y += from.width(); break;
      default: break;
    }
    const auto bits = [](float f) { return std::bit_cast<uint32_t>(f); };
    queue_change(rt, a, "nativeSetWindowCrop", {uint32_t(from.left), uint32_t(from.top), uint32_t(from.right), uint32_t(from.bottom)});
    queue_change(rt, a, "nativeSetMatrix", {bits(m[0]), bits(m[1]), bits(m[2]), bits(m[3])});
    queue_change(rt, a, "nativeSetPosition", {bits(float(x) - scale_x * float(from.left)), bits(float(y) - scale_y * float(from.top))});
    return 0;
  });
  // What only steers a screen's composition.
  for (const auto& p : std::initializer_list<std::pair<const char*, const char*>>{
           {"nativeSetDamageRegion", "(JJLandroid/graphics/Region;)V"}, {"nativeSetColorTransform", "(JJ[F[F)V"},
           {"nativeSetLuts", "(JJ[F[I[I[I[I)V"}}) {
    r.bind(sc, p.first, p.second, [](Runtime& rt, NativeArgs& a) -> uint64_t {
      transaction(rt, a.i64(0)), layer(rt, a.i64(2));
      return 0;
    }, S::kPartial, "sans effet sur l'image composée");
  }
  // Transaction::setTransparentRegionHint: the region's rectangles travel with the layer (also to
  // the first process); the compositor leaves them out of the layer's buffer.
  r.bind(sc, "nativeSetTransparentRegionHint", "(JJLandroid/graphics/Region;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::vector<uint32_t> rects;
    if (a.h(4) != kNull) {
      rt::Object& o = rt.nonnull(a.h(4), "Region");
      rt::Field* f = find_field(o.klass, "mNativeRegion", "J");
      int64_t native = f ? int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32)) : 0;
      SkRegion region = skia_region_of(rt, native);
      for (SkRegion::Iterator it(region); !it.done() && rects.size() < 64; it.next()) {
        const SkIRect& box = it.rect();
        for (int32_t v : {box.fLeft, box.fTop, box.fRight, box.fBottom}) rects.push_back(uint32_t(v));
      }
    }
    queue_change(rt, a, "nativeSetTransparentRegionHint", std::move(rects));
    return 0;
  }, S::kPartial, "région laissée hors du tampon de la couche par le compositeur");
  register_buffer_queue(r);
  r.bind(sc, "nativeApplyTransaction", "(JZZ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    apply_transaction(rt, *transaction(rt, a.i64(0)));
    return 0;
  }, S::kPartial, "appliquée et composée aussitôt, sans attente de vsync");
  r.bind(sc, "nativeAddTransactionCommittedListener", "(JLandroid/view/SurfaceControl$TransactionCommittedListener;)V",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           auto t = transaction(rt, a.i64(0));
           if (a.h(2) == kNull) rt.throw_npe("listener");
           auto listener = std::make_shared<rt::GlobalRef>(rt, a.h(2));
           std::lock_guard<std::mutex> guard(t->lock);
           t->callbacks.committed.push_back(std::move(listener));
           return 0;
         }, S::kPartial, "rappelé à l'application de la transaction");
  r.bind(sc, "nativeAddTransactionCompletedListener", "(JLjava/util/function/Consumer;)V",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           auto t = transaction(rt, a.i64(0));
           if (a.h(2) == kNull) rt.throw_npe("listener");
           auto listener = std::make_shared<rt::GlobalRef>(rt, a.h(2));
           std::lock_guard<std::mutex> guard(t->lock);
           t->callbacks.completed.push_back(std::move(listener));
           return 0;
         }, S::kPartial, "rappelé à l'application, avec une barrière déjà signalée");
  r.bind(sc, "nativeClearTransaction", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto t = transaction(rt, a.i64(0));
    std::vector<LayerOp> dropped;
    Callbacks callbacks;  // gone too: Transaction::clear
    std::lock_guard<std::mutex> guard(t->lock);
    dropped.swap(t->ops);
    callbacks.take(t->callbacks);
    return 0;
  });
  r.bind(sc, "nativeMergeTransaction", "(JJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    merge_transaction(*transaction(rt, a.i64(0)), *transaction(rt, a.i64(2)));
    return 0;
  });
  // Transaction::sanitize drops what the sending process may not change
  // (privileged layer flags...): the changes of an application are kept.
  r.bind(sc, "nativeSanitize", "(JII)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    transaction(rt, a.i64(0));
    return 0;
  });

  // android.hardware.SyncFence: fences of a compositor that presents at once,
  // signaled when created.
  const char* fence = "Landroid/hardware/SyncFence;";
  static const int64_t fence_free = register_free_function([](int64_t h) { release_fence(h); });
  r.bind(fence, "nGetDestructor", "()J", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(fence_free); });
  r.bind(fence, "nIncRef", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto f = fences().get(a.i64(0));
    if (!f) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] SyncFence invalide");
    f->refs.fetch_add(1);
    return 0;
  });
  r.bind(fence, "nIsValid", "(J)Z", [](Runtime&, NativeArgs& a) -> uint64_t {
    return rt::ret_bool(fences().get(a.i64(0)) != nullptr);
  });
  r.bind(fence, "nWait", "(JJ)Z", [](Runtime&, NativeArgs& a) -> uint64_t {
    return rt::ret_bool(fences().get(a.i64(0)) != nullptr);
  });
  r.bind(fence, "nGetSignalTime", "(J)J", [](Runtime&, NativeArgs& a) -> uint64_t {
    auto f = fences().get(a.i64(0));
    return rt::ret_long(f ? f->signal_time : -1);
  });
  r.bind(fence, "nGetFd", "(J)I", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(-1); },
         S::kPartial, "barrière sans descripteur");
}

}  // namespace aa::bridge
