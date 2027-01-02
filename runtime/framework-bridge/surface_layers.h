#pragma once
// The layers of the display as a process knows them, and what a transaction changes of them: shared by
// android.view.SurfaceControl (framework_surface.cpp), which also composes them, and ASurfaceControl
// (native_surface_control.cpp).

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "dex-engine/runtime.h"
#include "elf/elf_loader.h"  // AA_SYSV

namespace aa::bridge {

struct HardwareBuffer;

// In a child process, when nothing of it has a layer any more.
void layer_released_here(int32_t id);

// ui::Transform: where a point of a layer is in its parent, or on the display.
struct Placement {
  float dsdx = 1, dtdy = 0, dtdx = 0, dsdy = 1, x = 0, y = 0;
  bool operator==(const Placement&) const = default;
  bool moves_only() const { return dsdx == 1 && dtdy == 0 && dtdx == 0 && dsdy == 1; }
  Placement operator*(const Placement& child) const {
    return {dsdx * child.dsdx + dtdy * child.dtdx, dsdx * child.dtdy + dtdy * child.dsdy,
            dtdx * child.dsdx + dsdy * child.dtdx, dtdx * child.dtdy + dsdy * child.dsdy,
            dsdx * child.x + dtdy * child.y + x,   dtdx * child.x + dsdy * child.y + y};
  }
};

// FloatRect: nothing when it is empty.
struct LayerRect {
  float left = 0, top = 0, right = 0, bottom = 0;
  bool operator==(const LayerRect&) const = default;
  float width() const { return right - left; }
  float height() const { return bottom - top; }
  bool empty() const { return !(right > left && bottom > top); }
  LayerRect operator&(const LayerRect& o) const {
    const LayerRect r{std::max(left, o.left), std::max(top, o.top), std::min(right, o.right), std::min(bottom, o.bottom)};
    return r.empty() ? LayerRect{} : r;
  }
  bool covers(const LayerRect& o) const { return left <= o.left && top <= o.top && right >= o.right && bottom >= o.bottom; }
};

// What SurfaceFlinger knows of a layer. Copies of a SurfaceControl share it.
struct Layer {
  Layer() = default;
  Layer(const Layer&) = delete;
  Layer& operator=(const Layer&) = delete;
  ~Layer() { layer_released_here(id); }

  std::mutex lock;
  int32_t id = 0;  // the layer id, also its handle (the binder token SurfaceFlinger gives)
  std::string name;
  int32_t width = 0, height = 0, format = 0;
  int32_t create_flags = 0;     // ISurfaceComposerClient flags given to createSurface
  int32_t state_flags = 0;      // layer_state_t flags (setFlags)
  int32_t parent = 0;           // id of the parent layer, 0 for none
  int32_t relative_to = 0;      // id of the layer z is relative to, 0 for none
  int32_t z = 0;
  Placement placement;  // setPosition, setMatrix, setScale
  float alpha = 1;
  bool hidden = false;
  // Out of the tree: created with NOT_ADD_TO_ROOT and no parent, or
  // reparented to null (Transaction.remove). Neither it nor its children show.
  bool offscreen = false;
  bool effect = false;          // FX_SURFACE_EFFECT: a color layer, no buffer
  bool has_color = false;       // setColor on an effect layer
  float color[3] = {0, 0, 0};
  float background[4] = {0, 0, 0, 0};  // setBackgroundColor: what fills the layer's bounds under it
  LayerRect crop;               // setCrop: of the layer and those under it, in its space; empty: none
  // How its buffer is shown: the part of it (setBufferCrop), turned (setTransform: NATIVE_WINDOW_TRANSFORM_*), stretched
  // over a rectangle of the parent instead of `placement` (setDestinationFrame); empty: all of it, none.
  LayerRect buffer_crop, destination;
  int32_t buffer_transform = 0;
  int32_t data_space = 0;       // android_dataspace of its buffer
  int32_t transform_hint = 0;
  int32_t buffer_width = 0, buffer_height = 0;  // default buffer size (BLASTBufferQueue)
  // The other properties a transaction set, as the raw values of their
  // setter (by native name), for the compositor of J7-J8.
  std::map<std::string, std::vector<uint32_t>> properties;
  // In the process that composes: how many SurfaceControls each process has of it (0: this one),
  // and since when nobody has any.
  std::map<uint32_t, int> holders;
  int64_t unheld_since = 0;
};

// layer_state_t's flags.
enum LayerFlags : int32_t { kLayerHidden = 0x01, kLayerOpaque = 0x02, kLayerBackpressure = 0x100 };

// A buffer a transaction gives a layer (Transaction::setBuffer). Its picture is taken when the transaction is applied, as
// that of a BLASTBufferQueue's frame when it is posted: nothing reads the buffer after that.
struct LayerBuffer {
  std::shared_ptr<HardwareBuffer> buffer;  // never null: a layer loses its buffer by kNoBuffer
  // The ReleaseBufferCallback: the buffer is the caller's again, as another one or none replaces it. On the thread of the
  // callbacks, without the runtime's lock.
  std::function<void()> released;
};
constexpr const char* kSetBuffer = "setBuffer";
constexpr const char* kNoBuffer = "noBuffer";

// A change of a layer that a transaction carries (layer_state_t, one setter): the setter's
// native name, the layer's id and its values as the setter received them (floats by their bits).
// As data rather than code, a change made by a child process can be applied by the first one,
// which composes the display (ADR-012 M2a), and a transaction can travel in a Parcel. A buffer
// (kSetBuffer) does not: its picture goes as a frame of the layer.
struct LayerOp {
  std::string name;
  int32_t layer = 0;
  std::vector<uint32_t> values;
  std::shared_ptr<LayerBuffer> buffer = nullptr;
};

// What ASurfaceTransaction_setOnCommit and setOnComplete add to a transaction.
struct NativeTransactionCallback {
  void* context = nullptr;
  void(AA_SYSV* call)(void* context, void* stats) = nullptr;
  bool complete = false;  // once the transaction shows, rather than when it is applied
};

// Listeners of a transaction: TransactionCommittedListener and the
// Consumer<TransactionStats> of addTransactionCompletedListener; those of native code, with the
// ASurfaceControls it changes, which their statistics list.
struct Callbacks {
  std::vector<std::shared_ptr<rt::GlobalRef>> committed, completed;
  std::vector<NativeTransactionCallback> native;
  std::vector<std::shared_ptr<void>> controls;
  void take(Callbacks& o) {
    const auto all = [](auto& to, auto& from) {
      for (auto& one : from) to.push_back(std::move(one));
      from.clear();
    };
    all(committed, o.committed), all(completed, o.completed), all(native, o.native);
    for (auto& one : o.controls) changes(std::move(one));
    o.controls.clear();
  }
  void changes(std::shared_ptr<void> control) {  // once each
    if (std::find(controls.begin(), controls.end(), control) == controls.end()) controls.push_back(std::move(control));
  }
};

// Changes collected by a SurfaceControl.Transaction or an ASurfaceTransaction, applied in order.
struct Transaction {
  std::mutex lock;
  int64_t id = 0;  // getId(): unique in the process, as SurfaceComposerClient's
  std::vector<LayerOp> ops;
  Callbacks callbacks;
};

std::shared_ptr<Transaction> new_transaction();
// One more change. A buffer takes the place of the one the transaction had for that layer, which is released
// (releaseBufferIfOverwriting).
void add_change(Transaction& t, LayerOp op);
// Transaction::unsetBuffer: the transaction has no buffer for that layer any more.
void drop_buffer_change(Transaction& t, int32_t layer);
// Transaction::merge: the changes of another one after its own; the other is empty after it.
void merge_transaction(Transaction& t, Transaction& other);
// Transaction::apply; the transaction is empty after it. Of native code, without the runtime's lock...
void apply_transaction(Transaction& t);
// ... and of Java code: its listeners are called before it returns.
void apply_transaction(rt::Runtime& rt, Transaction& t);

// SurfaceComposerClient::createSurface of a layer for buffers (eFXSurfaceBufferState) under another one. It is held as by
// a SurfaceControl until the pointer and its copies are gone.
std::shared_ptr<Layer> create_buffer_layer(std::string name, const Layer& parent);
// The layer that shows a Surface's frames (Surface::getSurfaceControlHandle); null for one that no layer shows.
std::shared_ptr<Layer> layer_of_surface(int64_t surface);
// Those of the native handles of a SurfaceControl and of a SurfaceControl.Transaction; null for a released one.
std::shared_ptr<Layer> layer_of_handle(int64_t surface_control);
std::shared_ptr<Transaction> transaction_of_handle(int64_t transaction);

// Calls back what an applied transaction's native listeners asked for, and `released`, the buffers it replaced, in the
// order of TransactionCompletedListener::onTransactionCompleted: the commits now, the rest with the next vsync
// (native_surface_control.cpp). On a thread of its own, without the runtime's lock, as Android's are on a binder thread.
void finish_native_transaction(std::vector<NativeTransactionCallback> callbacks, std::vector<std::shared_ptr<void>> controls,
                               std::vector<std::function<void()>> released);

}  // namespace aa::bridge
