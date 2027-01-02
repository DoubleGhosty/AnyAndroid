// The input dispatcher (J8 of ADR-006): the host's events reach the windows of
// the application as Android's InputDispatcher
// (frameworks/native/services/inputflinger/dispatcher/InputDispatcher.cpp),
// InputPublisher/InputConsumer and android_view_InputEventReceiver.cpp
// deliver them, without a socket:
//  - the host's threads queue events (the inbound queue); a dispatcher thread
//    takes them in order, finds their window in the window manager's list
//    (aa.host.services.InputWindows, the WindowService's windows from the
//    top, as InputMonitor publishes gui::WindowInfo) and publishes them on the
//    window's connection, transformed to the window's space;
//  - a connection holds what its socket would: the published messages its
//    consumer has not read, and the wait queue of events not finished yet. A
//    message published before the application created the window's
//    InputEventReceiver waits there, as in the socket;
//  - the receiver's Looper reads the connection (a native callback posted to
//    its MessageQueue stands for the socket's fd callback), makes the Java
//    events (KeyEvent.obtain, android_view_MotionEvent_obtainAsCopy) and hands
//    them to InputEventReceiver.dispatchInputEvent; moves are batched until
//    the next frame consumes them (consumeBatchedInputEvents), as
//    InputConsumer does; finishInputEvent takes them out of the wait queue.
//
// As in InputDispatcher:
//  - a touch gesture goes to the window its ACTION_DOWN found (the topmost
//    visible touchable window whose touchable region holds the point; a
//    touch-modal window's region is the whole display, the window manager
//    sets it so); windows above it that watch outside touches get
//    ACTION_OUTSIDE; a scroll goes to the window under the pointer;
//  - keys and text go to the focused window, the topmost visible focusable
//    one; a window gets a focus event when it gains or loses the focus
//    (ViewRootImpl drops key events without it); a key waits for the events
//    sent before it to be finished, up to KEY_WAITING_FOR_EVENTS_TIMEOUT.
// Not done: touch occlusion and obscured flags, split touches and multiple
// pointers, injection permissions, the policy's key interception (global
// keys, fallback keys of unhandled keys), key repeats synthesized by the
// dispatcher (the host sends its own), resampling of batched moves (a batch
// is consumed whole), ANR timeouts, pointer capture and touch
// mode events.
#include "framework-bridge/input_dispatcher.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#include "common/clock.h"
#include "common/log.h"
#include "framework-bridge/bridge.h"
#include "framework-bridge/input_routing.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/motion_event.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;
using S = rt::ApiStatus;
using Type = InputEventInfo::Type;

// InputDispatcher's KEY_WAITING_FOR_EVENTS_TIMEOUT.
constexpr int64_t kKeyWaitingForEventsTimeout = 500'000'000;  // ns
// How long an application may take to write what the input method sent (RemoteInputConnection.MAX_WAIT_TIME_MILLIS).
constexpr int64_t kInputMethodTimeout = 2'000'000'000;  // ns

constexpr int32_t kVirtualKeyboard = -1;  // KeyCharacterMap.VIRTUAL_KEYBOARD
constexpr uint8_t kClassificationPinch = 5;  // MotionEvent.CLASSIFICATION_PINCH
constexpr float kPinchSeparation = 200;      // INITIAL_PINCH_SEPARATION_PX
constexpr int32_t kDefaultDisplay = 0;   // Display.DEFAULT_DISPLAY
constexpr int32_t kInvalidDisplay = -1;  // Display.INVALID_DISPLAY: the keys of a keyboard
constexpr int32_t kKeyActionDown = 0, kKeyActionUp = 1, kKeyActionMultiple = 2;
// KeyEvent.FLAG_FROM_SYSTEM: keys of an input device, from the user.
constexpr int32_t kKeyFlagFromSystem = 0x8;

// An event of the inbound queue (InputDispatcher's EventEntry): an injected
// event, text still to be typed, what the input method does, a focus change, or a call to the services (a new layout of
// the PC's keyboard).
struct Entry {
  enum class Kind { kMotion, kKey, kText, kCommit, kCompose, kFocus, kCall } kind = Kind::kKey;
  InputEventInfo info;
  int64_t event_time = 0, down_time = 0;  // monotonic nanoseconds
  uint64_t connection = 0;                // focus: the window's connection
  bool has_focus = false;
  int32_t caret = 0, target_start = 0, target_end = 0;  // kCompose
  std::function<void(Runtime&)> call;
};

// A message published on a connection (InputMessage), unread by its consumer.
struct Message {
  enum class Kind { kFocus, kKey, kMotion } kind = Kind::kKey;
  uint32_t seq = 0;
  bool has_focus = false;                 // focus
  int64_t down_time = 0, event_time = 0;  // key
  std::shared_ptr<MotionEvent> motion;    // motion: display coordinates, window transform
  InputEventInfo info;
  int32_t frame_left = 0, frame_top = 0;  // motion: the window's frame (to rebuild it in another process)
};

// An event published and not finished yet (an entry of the wait queue).
struct InFlight {
  bool focus = false;  // focus events are not reported
  InputEventInfo info;
};

// InputConsumer's batch of moves of one device and source.
struct Batch {
  std::shared_ptr<MotionEvent> event;  // the first move, with the later ones as samples
  std::vector<uint32_t> seqs;
  InputEventInfo last;
};

// A window's input connection: the server end the window manager registered
// (the dispatcher's Connection) and the client end its InputEventReceiver
// reads (NativeInputEventReceiver and its InputConsumer). The GlobalRef is
// only made and released with the runtime's GIL held (natives, Looper).
struct Connection {
  uint64_t id = 0;
  std::string name;
  bool closed = false;                  // the window manager removed its channel
  int64_t receiver = 0;                 // InputEventReceiver handle, 0 before nativeInit
  std::shared_ptr<rt::GlobalRef> weak;  // WeakReference<InputEventReceiver>
  int64_t queue = 0;                    // MessageQueue.mPtr of its Looper
  std::deque<Message> socket;           // published, not read
  bool callback_posted = false;         // a read is posted to the Looper
  std::map<uint32_t, InFlight> wait_queue;
  std::map<uint32_t, std::vector<uint32_t>> chains;  // batch seq -> the seqs of its earlier samples
  std::optional<Batch> batch;
  bool batched_event_pending = false;  // NativeInputEventReceiver::mBatchedInputEventPending
  // Across processes (ADR-012 M2b). In the first process: the child whose receiver reads the
  // connection (its messages go there instead of a local Looper). In a child: the process whose
  // dispatcher publishes on it (finished events go back there).
  uint32_t remote_pid = 0;
  uint32_t owner = 0;
};

struct Dispatcher {
  std::mutex lock;
  std::condition_variable changed;  // inbound queue, finished events, busy
  std::deque<Entry> inbound;
  std::vector<InputWindow> windows;  // from the top
  std::map<uint64_t, std::shared_ptr<Connection>> connections;
  std::map<int64_t, uint64_t> receivers;  // receiver handle -> connection
  Runtime* runtime = nullptr;             // of the receivers, set by the first one
  uint32_t next_seq = 1;
  uint64_t focused = 0;       // connection of the focused window
  uint64_t touch_target = 0;  // connection of the window of the current gesture
  uint64_t mouse_target = 0;  // the same for a gesture of the mouse
  uint64_t hovered = 0;       // connection of the window under the mouse, no button held
  bool thread_started = false;
  bool busy = false;  // the dispatcher thread works outside the lock
  std::optional<int64_t> key_wait_deadline;
  // Host side: the down time of the current gesture and of the keys held.
  std::optional<int64_t> gesture_down_time;
  float mouse_x = 0, mouse_y = 0;
  int32_t mouse_buttons = 0;
  bool mouse_inside = false;  // it hovers
  int64_t mouse_down_time = 0;
  Entry touch_last, mouse_last;  // the last event of each gesture
  // DragState: the gesture that moves what an application drags goes to the window manager, no longer to a window.
  enum class Drag { kNone, kTouch, kMouse } drag = Drag::kNone;
  int32_t drag_pointer = 0;
  float pinch_separation = 0;  // between the two fingers of a pinch; 0 without one
  std::map<std::pair<int32_t, int32_t>, int64_t> key_down_times;  // by keyboard and key code
  std::vector<Entry> early_calls;  // before there was a runtime to make them
  uint32_t texts_sent = 0, texts_done = 0;  // by the input method to an editor, and written there
  int64_t text_time = 0;                    // of the last one sent
  std::shared_ptr<std::function<void(const InputFinished&)>> listener;
};

Dispatcher& dispatcher() {
  static auto* d = new Dispatcher;  // never destroyed: its thread outlives main
  return *d;
}

// A posted read of a connection: the Looper to post to.
struct Post {
  uint64_t connection = 0;
  int64_t receiver = 0, queue = 0;
};

// Sends reports to the listener; called without holding the lock.
void emit(std::vector<InputFinished>& reports) {
  if (reports.empty()) return;
  Dispatcher& d = dispatcher();
  std::shared_ptr<std::function<void(const InputFinished&)>> listener;
  {
    std::lock_guard<std::mutex> guard(d.lock);
    listener = d.listener;
  }
  if (listener) {
    for (const InputFinished& r : reports) (*listener)(r);
  }
  reports.clear();
}

InputFinished dropped(const InputEventInfo& info, uint32_t seq, std::string window, std::string reason) {
  InputFinished r;
  r.seq = seq;
  r.dropped = true;
  r.reason = std::move(reason);
  r.window = std::move(window);
  r.event = info;
  return r;
}

std::shared_ptr<Connection> connection_locked(Dispatcher& d, uint64_t id) {
  auto it = d.connections.find(id);
  return it == d.connections.end() ? nullptr : it->second;
}

std::shared_ptr<Connection> receiver_connection_locked(Dispatcher& d, int64_t receiver) {
  auto it = d.receivers.find(receiver);
  if (it == d.receivers.end()) return nullptr;
  auto c = connection_locked(d, it->second);
  return c && c->receiver == receiver ? c : nullptr;
}

std::shared_ptr<Connection> ensure_connection_locked(Dispatcher& d, uint64_t id) {
  auto& c = d.connections[id];
  if (!c) {
    c = std::make_shared<Connection>();
    c->id = id;
  }
  return c;
}

const InputWindow* window_locked(const Dispatcher& d, uint64_t connection) {
  for (const InputWindow& w : d.windows) {
    if (w.connection == connection) return &w;
  }
  return nullptr;
}

// Drops what a connection holds: its unread messages, its batch and its
// unfinished events (abortBrokenDispatchCycle).
void abort_connection_locked(Connection& c, const std::string& reason, std::vector<InputFinished>& reports) {
  for (auto& [seq, f] : c.wait_queue) {
    if (!f.focus) reports.push_back(dropped(f.info, seq, c.name, reason));
  }
  c.wait_queue.clear();
  c.socket.clear();
  c.chains.clear();
  c.batch.reset();
  c.batched_event_pending = false;
}

// InputPublisher: the message gets the next sequence number and joins the
// socket and the wait queue. A read of the connection is posted when its
// receiver exists and none is pending.
std::optional<Post> publish_locked(Dispatcher& d, Connection& c, Message m) {
  uint32_t seq = d.next_seq++;
  if (seq == 0) seq = d.next_seq++;  // 0 is not a sequence number
  m.seq = seq;
  c.wait_queue[seq] = InFlight{m.kind == Message::Kind::kFocus, m.info};
  c.socket.push_back(std::move(m));
  if (c.remote_pid != 0 || c.receiver == 0 || c.callback_posted) return std::nullopt;
  c.callback_posted = true;
  return Post{c.id, c.receiver, c.queue};
}

bool consume_events(Runtime& rt, int64_t receiver, bool consume_batches);

// --- Across processes (ADR-012 M2b) -------------------------------------------------------------
//
// The dispatcher of the first process publishes on the connection of a window whose receiver lives
// in a child process: the messages go to that child (EVENT, with the dispatcher's sequence
// number), which puts them in its own connection of the same id and reads them on its Looper as
// here (batches and chains included). The child tells when its receiver attaches (ATTACH) or goes
// (DETACH), and the fate of each event (FINISHED): the first process applies it to its wait queue.

enum InputMessage : uint8_t { kInputEvent = 1, kInputAttach = 2, kInputFinished = 3, kInputDetach = 4 };

struct Writer {
  std::string out;
  void u8(uint8_t v) { out.push_back(char(v)); }
  void u32(uint32_t v) { out.append(reinterpret_cast<const char*>(&v), 4); }
  void u64(uint64_t v) { out.append(reinterpret_cast<const char*>(&v), 8); }
  void f32(float v) { out.append(reinterpret_cast<const char*>(&v), 4); }
  void str(const std::string& v) {
    u32(uint32_t(v.size()));
    out += v;
  }
};
struct Reader {
  const std::string& in;
  size_t at = 1;
  bool ok = true;
  template <typename T>
  T get() {
    T v{};
    if (at + sizeof(T) > in.size()) {
      ok = false;
      return v;
    }
    std::memcpy(&v, in.data() + at, sizeof(T));
    at += sizeof(T);
    return v;
  }
  std::string str() {
    uint32_t n = get<uint32_t>();
    if (!ok || at + n > in.size()) {
      ok = false;
      return {};
    }
    std::string v(in.data() + at, n);
    at += n;
    return v;
  }
};

std::string encode_event(uint64_t connection, const Message& m) {
  Writer w;
  w.u8(kInputEvent);
  w.u64(connection);
  w.u32(m.seq);
  w.u8(uint8_t(m.kind));
  w.u8(m.has_focus ? 1 : 0);
  w.u64(uint64_t(m.down_time));
  w.u64(uint64_t(m.event_time));
  const InputEventInfo& e = m.info;
  w.u8(uint8_t(e.type));
  w.u32(uint32_t(e.action));
  w.f32(e.x);
  w.f32(e.y);
  w.f32(e.horizontal);
  w.f32(e.vertical);
  w.u32(uint32_t(e.key_code));
  w.u32(uint32_t(e.meta_state));
  w.u32(uint32_t(e.repeat));
  w.u32(uint32_t(e.device_id));
  w.u32(uint32_t(e.scan_code));
  w.u32(uint32_t(e.characters.size()));
  for (char16_t c : e.characters) w.out.append(reinterpret_cast<const char*>(&c), 2);
  w.u32(uint32_t(e.buttons));
  w.u32(uint32_t(e.action_button));
  w.f32(e.scale);
  w.u8(uint8_t(e.fingers.size()));
  for (const TouchPointer& f : e.fingers) {
    w.u32(uint32_t(f.id));
    w.f32(f.x);
    w.f32(f.y);
  }
  w.u32(uint32_t(m.frame_left));
  w.u32(uint32_t(m.frame_top));
  return w.out;
}

using Sends = std::vector<std::pair<uint32_t, std::string>>;

// The messages of a remote connection, for its child (under the lock). Focus events are not
// reported: they leave the wait queue as they go.
void flush_remote_locked(Connection& c, Sends& sends) {
  if (c.remote_pid == 0) return;
  while (!c.socket.empty()) {
    Message m = std::move(c.socket.front());
    c.socket.pop_front();
    if (m.kind == Message::Kind::kFocus) c.wait_queue.erase(m.seq);
    sends.emplace_back(c.remote_pid, encode_event(c.id, m));
  }
}

void send_all(Sends& sends) {
  for (auto& [pid, payload] : sends) input_send(pid, payload);
  sends.clear();
}

std::string encode_short(InputMessage kind, uint64_t connection) {
  Writer w;
  w.u8(kind);
  w.u64(connection);
  return w.out;
}

// In a child: the reports of a connection the first process publishes on go back to it; the
// others go to the listener.
void deliver_reports(uint64_t connection, uint32_t owner, std::vector<InputFinished>& reports) {
  if (owner == 0) {
    emit(reports);
    return;
  }
  for (const InputFinished& r : reports) {
    Writer w;
    w.u8(kInputFinished);
    w.u64(connection);
    w.u32(r.seq);
    w.u8(r.handled ? 1 : 0);
    w.u8(r.dropped ? 1 : 0);
    w.str(r.reason);
    input_send(owner, w.out);
  }
  reports.clear();
}


// Posts reads to the Looper of their receivers (the GIL held). A queue that
// is gone drops the connection's events.
void post_reads(Runtime& rt, const std::vector<Post>& posts) {
  for (const Post& p : posts) {
    try {
      post_queue_callback(rt, p.queue, clock::monotonic_nanos(), [receiver = p.receiver](Runtime& rt2) {
        consume_events(rt2, receiver, false);
      });
    } catch (const rt::JavaThrow&) {
      Dispatcher& d = dispatcher();
      std::vector<InputFinished> reports;
      uint32_t owner = 0;
      {
        std::lock_guard<std::mutex> guard(d.lock);
        if (auto c = connection_locked(d, p.connection); c && c->receiver == p.receiver) {
          abort_connection_locked(*c, "boucle de la fenêtre arrêtée", reports);
          c->callback_posted = false;
          owner = c->owner;
        }
      }
      d.changed.notify_all();
      deliver_reports(p.connection, owner, reports);
    }
  }
}

// --- The consumer (the receiver's Looper thread) ---------------------------------------------

bool can_add_sample(const Batch& b, const MotionEvent& m) {
  const MotionEvent& head = *b.event;
  if (head.device_id() != m.device_id() || head.source() != m.source() || head.action_masked() != m.action_masked() ||
      head.pointer_count() != m.pointer_count()) {
    return false;
  }
  for (size_t i = 0; i < head.pointer_count(); i++) {
    if (head.pointer_id(i) != m.pointer_id(i)) return false;
  }
  return true;
}

// Each move of a pinch says how much it changed since the one before: none may hide in another's history.
bool batchable(const MotionEvent& m) {
  if (m.classification() == kClassificationPinch) return false;
  int32_t a = m.action_masked();
  return a == kMotionActionMove || a == kMotionActionHoverMove;
}

// The batch as one event: the seq of its last sample, the others chained.
Message take_batch_locked(Connection& c) {
  Batch b = std::move(*c.batch);
  c.batch.reset();
  Message m;
  m.kind = Message::Kind::kMotion;
  m.seq = b.seqs.back();
  m.motion = std::move(b.event);
  m.info = b.last;
  b.seqs.pop_back();
  if (!b.seqs.empty()) c.chains[m.seq] = std::move(b.seqs);
  return m;
}

// InputConsumer::consume: the next event to dispatch, moves gathered in the
// batch. `notify` is set when a new batch waits for the next frame.
std::optional<Message> take_next_locked(Connection& c, bool consume_batches, bool* consumed_batch, bool* notify,
                                        uint32_t* batch_source, std::vector<InputFinished>& reports) {
  while (!c.socket.empty()) {
    Message m = std::move(c.socket.front());
    c.socket.pop_front();
    if (m.kind == Message::Kind::kMotion) {
      if (c.batch) {
        if (batchable(*m.motion) && can_add_sample(*c.batch, *m.motion)) {
          c.batch->event->add_sample(m.motion->event_time(), &m.motion->raw_pointer_coords(0), m.motion->id());
          c.batch->seqs.push_back(m.seq);
          c.batch->last = m.info;
          continue;
        }
        const MotionEvent& head = *c.batch->event;
        if (m.motion->action_masked() == kMotionActionCancel && head.device_id() == m.motion->device_id() &&
            head.source() == m.motion->source()) {
          // No need to process the moves of a cancelled gesture: finished, not handled.
          for (uint32_t seq : c.batch->seqs) {
            auto it = c.wait_queue.find(seq);
            if (it == c.wait_queue.end()) continue;
            InputFinished r;
            r.seq = seq;
            r.window = c.name;
            r.event = it->second.info;
            reports.push_back(std::move(r));
            c.wait_queue.erase(it);
          }
          c.batch.reset();
          return m;
        }
        // It cannot join the batch: the batch goes first, the message waits.
        c.socket.push_front(std::move(m));
        return take_batch_locked(c);
      }
      if (batchable(*m.motion)) {
        Batch b;
        b.event = std::make_shared<MotionEvent>();
        b.event->copy_from(*m.motion, true);
        b.seqs.push_back(m.seq);
        b.last = m.info;
        c.batch = std::move(b);
        continue;
      }
    }
    return m;
  }
  if (c.batch) {
    if (consume_batches) {
      *consumed_batch = true;
      return take_batch_locked(c);
    }
    if (!c.batched_event_pending) {
      c.batched_event_pending = true;
      *notify = true;
      *batch_source = c.batch->event->source();
    }
  }
  return std::nullopt;
}

uint32_t lo(int64_t v) { return uint32_t(uint64_t(v)); }
uint32_t hi(int64_t v) { return uint32_t(uint64_t(v) >> 32); }

// android_view_KeyEvent_obtainAsCopy: KeyEvent.obtain(id, downTime, eventTime,
// action, code, repeat, metaState, deviceId, scanCode, flags, source,
// displayId, hmac, characters), times in nanoseconds.
Handle obtain_key_event(Runtime& rt, const Message& m) {
  const InputEventInfo& e = m.info;
  rt::GlobalRef hmac(rt, rt.new_array("[B", 32));  // INVALID_HMAC
  rt::GlobalRef characters(rt, e.type == Type::kCharacters ? rt.new_string(e.characters) : kNull);
  return Handle(rt.call_static("Landroid/view/KeyEvent;", "obtain",
                               "(IJJIIIIIIIII[BLjava/lang/String;)Landroid/view/KeyEvent;",
                               {uint32_t(next_input_event_id()), lo(m.down_time), hi(m.down_time), lo(m.event_time),
                                hi(m.event_time), uint32_t(e.action), uint32_t(e.key_code), uint32_t(e.repeat),
                                uint32_t(e.meta_state), uint32_t(e.device_id), uint32_t(e.scan_code),
                                uint32_t(kKeyFlagFromSystem), kSourceKeyboard, uint32_t(kInvalidDisplay), hmac.get(), characters.get()}));
}

// An event published to a receiver that went away: out of the wait queue.
void abandon(int64_t receiver, uint32_t seq, const std::string& reason) {
  Dispatcher& d = dispatcher();
  std::vector<InputFinished> reports;
  uint64_t connection = 0;
  uint32_t owner = 0;
  {
    std::lock_guard<std::mutex> guard(d.lock);
    auto c = receiver_connection_locked(d, receiver);
    if (!c) return;
    connection = c->id;
    owner = c->owner;
    std::vector<uint32_t> seqs{seq};
    if (auto chain = c->chains.find(seq); chain != c->chains.end()) {
      seqs.insert(seqs.begin(), chain->second.begin(), chain->second.end());
      c->chains.erase(chain);
    }
    for (uint32_t s : seqs) {
      auto it = c->wait_queue.find(s);
      if (it == c->wait_queue.end()) continue;
      if (!it->second.focus) reports.push_back(dropped(it->second.info, s, c->name, reason));
      c->wait_queue.erase(it);
    }
  }
  d.changed.notify_all();
  deliver_reports(connection, owner, reports);
}

// One event to Java: a focus event to InputEventReceiver.dispatchFocusEvent
// (which finishes it), the others made into Java events for
// dispatchInputEvent. In Android 17 both are static and take the
// WeakReference: false when the receiver is collected or disposed. An
// exception of the application goes up to its Looper, as
// raiseAndClearException does.
void deliver(Runtime& rt, int64_t receiver, const rt::GlobalRef& weak, const Message& m) {
  const char* ier = "Landroid/view/InputEventReceiver;";
  if (m.kind == Message::Kind::kFocus) {
    bool alive = (rt.call_static(ier, "dispatchFocusEvent", "(Ljava/lang/ref/WeakReference;IZ)Z",
                                 {weak.get(), m.seq, uint32_t(m.has_focus)}) & 1) != 0;
    if (!alive) abandon(receiver, m.seq, "récepteur disparu");
    return;
  }
  Handle event = kNull;
  try {
    event = m.kind == Message::Kind::kKey ? obtain_key_event(rt, m) : obtain_motion_event(rt, *m.motion);
  } catch (const rt::JavaThrow& t) {
    std::string why = rt.describe_throwable(t.exception);
    log::warn("input", "événement d'entrée non construit (" + describe_input_event(m.info) + ") : " +
                           why.substr(0, why.find('\n')));
    abandon(receiver, m.seq, "événement Java impossible à construire");
    return;
  }
  rt::GlobalRef keep(rt, event);
  bool alive = (rt.call_static(ier, "dispatchInputEvent", "(Ljava/lang/ref/WeakReference;ILandroid/view/InputEvent;)Z",
                               {weak.get(), m.seq, event}) & 1) != 0;
  if (!alive) abandon(receiver, m.seq, "récepteur disparu");
}

// NativeInputEventReceiver::consumeEvents: reads the connection and
// dispatches its events until it is empty; true when a batch was consumed.
bool consume_events(Runtime& rt, int64_t receiver, bool consume_batches) {
  Dispatcher& d = dispatcher();
  bool consumed_batch = false;
  std::shared_ptr<rt::GlobalRef> weak;
  uint64_t connection = 0;
  uint32_t owner = 0;
  {
    std::lock_guard<std::mutex> guard(d.lock);
    auto c = receiver_connection_locked(d, receiver);
    if (!c) return false;
    connection = c->id;
    owner = c->owner;
    if (consume_batches) {
      c->batched_event_pending = false;
    } else {
      c->callback_posted = false;
    }
    weak = c->weak;
  }
  while (true) {
    std::optional<Message> next;
    bool notify = false;
    uint32_t source = 0;
    std::vector<InputFinished> reports;
    {
      std::lock_guard<std::mutex> guard(d.lock);
      auto c = receiver_connection_locked(d, receiver);
      if (!c) return consumed_batch;  // disposed by an event's handler
      next = take_next_locked(*c, consume_batches, &consumed_batch, &notify, &source, reports);
    }
    if (!reports.empty()) {
      d.changed.notify_all();
      deliver_reports(connection, owner, reports);
    }
    if (notify) {
      // A batch waits: the receiver asks its next frame to consume it.
      bool alive = (rt.call_static("Landroid/view/InputEventReceiver;", "dispatchBatchedInputEventPending",
                                   "(Ljava/lang/ref/WeakReference;I)Z", {weak->get(), source}) & 1) != 0;
      if (!alive) {
        std::lock_guard<std::mutex> guard(d.lock);
        if (auto c = receiver_connection_locked(d, receiver)) c->batched_event_pending = false;
      }
      return consumed_batch;
    }
    if (!next) return consumed_batch;
    deliver(rt, receiver, *weak, *next);
  }
}

// --- The dispatcher thread ---------------------------------------------------------------------

// A Java-free motion event for a window (InputDispatcher's dispatch entry):
// the pointers at display coordinates, the window's frame offset as its
// transform, the display's (identity) as the raw one. A touch's ACTION_UP
// has no pressure, as the shell's `input tap` sends it.
std::shared_ptr<MotionEvent> make_motion(const Entry& e, int32_t action, const InputRect& frame) {
  const bool scroll = e.info.type == Type::kScroll;
  const bool pinch = e.info.type == Type::kPinch;
  const bool mouse = scroll || pinch || e.info.type == Type::kMouse;
  std::vector<TouchPointer> fingers = e.info.fingers;
  if (fingers.empty()) fingers.push_back(TouchPointer{0, e.info.x, e.info.y});
  std::vector<PointerProperties> props(fingers.size());
  std::vector<PointerCoords> coords(fingers.size());
  for (size_t i = 0; i < fingers.size(); i++) {
    props[i].id = fingers[i].id;
    props[i].tool_type = mouse && !pinch ? kToolTypeMouse : kToolTypeFinger;
    coords[i].set_axis_value(kAxisX, fingers[i].x);
    coords[i].set_axis_value(kAxisY, fingers[i].y);
    if (scroll) {
      coords[i].set_axis_value(kAxisVScroll, e.info.vertical);
      coords[i].set_axis_value(kAxisHScroll, e.info.horizontal);
    } else if (pinch) {
      if (i == 0) coords[i].set_axis_value(kAxisGesturePinchScaleFactor, e.info.scale);
      coords[i].set_axis_value(kAxisPressure, 1.0f);
    } else if (mouse) {
      coords[i].set_axis_value(kAxisPressure, e.info.buttons != 0 ? 1.0f : 0.0f);
    } else {
      coords[i].set_axis_value(kAxisPressure, action == kMotionActionUp ? 0.0f : 1.0f);
      coords[i].set_axis_value(kAxisSize, 1.0f);
    }
  }
  UiTransform transform;
  transform.set(-float(frame.left), -float(frame.top));
  UiTransform raw;  // the display: no rotation, no offset
  float cursor_x = mouse ? e.info.x : kInvalidCursorPosition;
  float cursor_y = mouse ? e.info.y : kInvalidCursorPosition;
  auto m = std::make_shared<MotionEvent>();
  m->initialize(next_input_event_id(), mouse ? kHostMouse : kTouchscreen, mouse ? kSourceMouse : kSourceTouchscreen,
                kDefaultDisplay, MotionEvent::Hmac{}, action, e.info.action_button, 0, 0, e.info.meta_state,
                e.info.buttons, pinch ? kClassificationPinch : 0, transform, 1.0f, 1.0f, cursor_x, cursor_y, raw, e.down_time, e.event_time,
                fingers.size(), props.data(), coords.data());
  return m;
}

// Publishes an event on a window's connection, the motion transformed to the
// window; false (with a report) when the window or its connection is gone.
bool publish_event_locked(Dispatcher& d, const Entry& e, uint64_t connection, int32_t action,
                          std::vector<Post>& posts, std::vector<InputFinished>& reports) {
  InputEventInfo info = e.info;
  info.action = action;
  const InputWindow* w = window_locked(d, connection);
  auto c = connection_locked(d, connection);
  if (!w || !c || c->closed) {
    reports.push_back(dropped(info, 0, c ? c->name : std::string(), "fenêtre retirée"));
    return false;
  }
  Message m;
  m.info = info;
  if (e.kind == Entry::Kind::kMotion) {
    m.kind = Message::Kind::kMotion;
    m.motion = make_motion(e, action, w->frame);
    m.down_time = e.down_time;
    m.event_time = e.event_time;
    m.frame_left = w->frame.left;
    m.frame_top = w->frame.top;
  } else {
    m.kind = Message::Kind::kKey;
    m.down_time = e.down_time;
    m.event_time = e.event_time;
  }
  if (auto p = publish_locked(d, *c, std::move(m))) posts.push_back(*p);
  return true;
}

// The window under the mouse changes (getHoveringWindowsLocked): the old one sees it leave, the new one enter.
void hover_locked(Dispatcher& d, const Entry& e, uint64_t window, std::vector<Post>& posts,
                  std::vector<InputFinished>& reports) {
  if (d.hovered != 0 && d.hovered != window && window_locked(d, d.hovered)) {
    Entry leaving = e;
    leaving.info.type = Type::kMouse;
    leaving.info.action_button = 0;
    leaving.info.fingers.clear();
    publish_event_locked(d, leaving, d.hovered, kMotionActionHoverExit, posts, reports);
  }
  const bool entered = d.hovered != window;
  d.hovered = window;
  if (window != 0) {
    publish_event_locked(d, e, window, entered ? kMotionActionHoverEnter : kMotionActionHoverMove, posts, reports);
  }
}

// InputDispatcher::addDragEventLocked, and the drag window's DragInputEventReceiver: where the dragging finger (or the
// mouse) goes, and how the gesture ends, for DragDrop, which finds the window under it.
std::function<void(Runtime&)> drag_locked(Dispatcher& d, const Entry& e, std::vector<InputFinished>& reports) {
  InputFinished seen;
  seen.handled = true;
  seen.window = "drag";
  seen.event = e.info;
  reports.push_back(std::move(seen));
  float x = e.info.x, y = e.info.y;
  int32_t index = 0;
  for (size_t i = 0; i < e.info.fingers.size(); i++) {
    if (e.info.fingers[i].id != d.drag_pointer) continue;
    x = e.info.fingers[i].x, y = e.info.fingers[i].y;
    index = int32_t(i);
  }
  int32_t action = e.info.action & 0xFF;  // MotionEvent.ACTION_MASK
  if (action == kMotionActionPointerUp && (e.info.action >> 8) == index) action = kMotionActionUp;
  if (action == kMotionActionUp || action == kMotionActionCancel) {
    d.drag = Dispatcher::Drag::kNone;
  } else if (action != kMotionActionMove) {
    return {};
  }
  return [action, x, y, meta = e.info.meta_state](Runtime& rt) {
    rt.call_static("Laa/host/services/DragDrop;", "onMotion", "(IFFI)V",
                   {uint32_t(action), std::bit_cast<uint32_t>(x), std::bit_cast<uint32_t>(y), uint32_t(meta)});
  };
}

// The mouse (InputDispatcher::DispatcherTouchState::findTouchedWindowTargets): the window under it while it hovers, that
// of its ACTION_DOWN while a button is held.
void dispatch_mouse_locked(Dispatcher& d, const Entry& e, std::vector<Post>& posts,
                           std::vector<InputFinished>& reports) {
  const int32_t action = e.info.action;
  if (action == kMotionActionHoverMove) {
    const int over = find_touched_window(d.windows, e.info.x, e.info.y);
    hover_locked(d, e, over < 0 ? 0 : d.windows[size_t(over)].connection, posts, reports);
    return;
  }
  if (action == kMotionActionHoverExit) {
    hover_locked(d, e, 0, posts, reports);
    return;
  }
  if (action == kMotionActionDown) {
    hover_locked(d, e, 0, posts, reports);  // an ACTION_DOWN ends the hover
    const int touched = find_touched_window(d.windows, e.info.x, e.info.y);
    for (size_t i : find_outside_targets(d.windows, touched)) {
      publish_event_locked(d, e, d.windows[i].connection, kMotionActionOutside, posts, reports);
    }
    d.mouse_target = touched < 0 ? 0 : d.windows[size_t(touched)].connection;
  }
  if (d.mouse_target == 0) {
    reports.push_back(dropped(e.info, 0, {}, action == kMotionActionDown ? "aucune fenêtre touchée" : "pas de geste en cours"));
    return;
  }
  d.mouse_last = e;
  const uint64_t target = d.mouse_target;
  if (action == kMotionActionUp || action == kMotionActionCancel) d.mouse_target = 0;
  publish_event_locked(d, e, target, action, posts, reports);
}

// InputDispatcher::dispatchMotionLocked: the windows of a touch or a scroll.
// The fingers of a gesture all go to the window of the first one.
void dispatch_motion_locked(Dispatcher& d, const Entry& e, std::vector<Post>& posts,
                            std::vector<InputFinished>& reports) {
  const int32_t action = e.info.action;
  if (e.info.type == Type::kMouse || e.info.type == Type::kPinch) {
    dispatch_mouse_locked(d, e, posts, reports);
    return;
  }
  if (e.info.type == Type::kScroll) {
    int touched = find_touched_window(d.windows, e.info.x, e.info.y);
    if (touched < 0) {
      reports.push_back(dropped(e.info, 0, {}, "aucune fenêtre sous le pointeur"));
      return;
    }
    publish_event_locked(d, e, d.windows[size_t(touched)].connection, action, posts, reports);
    return;
  }
  if (action == kMotionActionDown) {
    int touched = find_touched_window(d.windows, e.info.x, e.info.y);
    for (size_t i : find_outside_targets(d.windows, touched)) {
      publish_event_locked(d, e, d.windows[i].connection, kMotionActionOutside, posts, reports);
    }
    if (touched < 0) {
      d.touch_target = 0;
      reports.push_back(dropped(e.info, 0, {}, "aucune fenêtre touchée"));
      return;
    }
    d.touch_target = d.windows[size_t(touched)].connection;
  } else if (d.touch_target == 0) {
    reports.push_back(dropped(e.info, 0, {}, "pas de geste en cours"));
    return;
  }
  d.touch_last = e;
  uint64_t target = d.touch_target;
  if (action == kMotionActionUp || action == kMotionActionCancel) d.touch_target = 0;
  publish_event_locked(d, e, target, action, posts, reports);
}

// The key events of typed text, at the text's time.
std::vector<Entry> typed_entries(const KeyCharacterMap* map, const Entry& text) {
  std::vector<Entry> out;
  for (TextStroke& s : text_to_strokes(map, text.info.characters)) {
    Entry k;
    k.kind = Entry::Kind::kKey;
    k.event_time = k.down_time = text.event_time;
    if (s.multiple) {
      k.info.type = Type::kCharacters;
      k.info.action = kKeyActionMultiple;  // KEYCODE_UNKNOWN, no repeat
      k.info.characters = std::move(s.characters);
    } else {
      k.info.type = Type::kKey;
      k.info.action = s.down ? kKeyActionDown : kKeyActionUp;
      k.info.key_code = s.key_code;
      k.info.meta_state = s.meta_state;
    }
    out.push_back(std::move(k));
  }
  return out;
}

bool is_key(const Entry& e) {
  return e.kind == Entry::Kind::kKey || e.kind == Entry::Kind::kText || e.kind == Entry::Kind::kCommit ||
         e.kind == Entry::Kind::kCompose;
}

// The editor's input connection gets what the input method does (InputMethodService.edit); false without one.
bool send_to_editor(Runtime& rt, const Entry& e) {
  Dispatcher& d = dispatcher();
  uint32_t token;
  {
    std::lock_guard<std::mutex> guard(d.lock);
    token = ++d.texts_sent;
    d.text_time = clock::monotonic_nanos();
  }
  bool sent = false;
  try {
    rt::GlobalRef text(rt, rt.new_string(e.info.characters));
    sent = rt.call_static("Laa/host/services/InputMethodService;", "hostText", "(ZLjava/lang/String;IIII)Z",
                          {e.kind == Entry::Kind::kCommit, text.get(), uint32_t(e.caret), uint32_t(e.target_start),
                           uint32_t(e.target_end), token}) != 0;
  } catch (const rt::JavaThrow&) {
    log::warn("input", "exception Java pendant l'envoi d'un texte de la méthode d'entrée");
  }
  if (!sent) input_method_text_done(token);
  return sent;
}

bool any_unfinished_locked(const Dispatcher& d) {
  if (d.texts_sent != d.texts_done && clock::monotonic_nanos() < d.text_time + kInputMethodTimeout) return true;
  for (const auto& [id, c] : d.connections) {
    if (!c->wait_queue.empty()) return true;
  }
  return false;
}

// The dispatcher thread (InputDispatcher::dispatchOnce): attached to the
// runtime only while it posts to a Looper or types text.
void run_dispatcher() {
  Dispatcher& d = dispatcher();
  std::unique_lock<std::mutex> guard(d.lock);
  while (true) {
    d.changed.wait(guard, [&] { return !d.inbound.empty(); });
    const Entry& head = d.inbound.front();
    // shouldWaitToSendKeyLocked: a key waits for the events sent before it,
    // which may move the focus.
    if (is_key(head) && any_unfinished_locked(d)) {
      int64_t now = clock::monotonic_nanos();
      if (!d.key_wait_deadline) d.key_wait_deadline = now + kKeyWaitingForEventsTimeout;
      if (now < *d.key_wait_deadline) {
        d.changed.wait_for(guard, std::chrono::nanoseconds(*d.key_wait_deadline - now));
        continue;
      }
      log::warn("input", "touche envoyée avant la fin des événements précédents");
    }
    if (is_key(head)) d.key_wait_deadline.reset();
    Entry e = std::move(d.inbound.front());
    d.inbound.pop_front();
    std::vector<Post> posts;
    std::vector<InputFinished> reports;
    std::optional<Entry> text;
    std::function<void(Runtime&)> call;
    switch (e.kind) {
      case Entry::Kind::kFocus:
        if (auto c = connection_locked(d, e.connection); c && !c->closed) {
          Message m;
          m.kind = Message::Kind::kFocus;
          m.has_focus = e.has_focus;
          if (auto p = publish_locked(d, *c, std::move(m))) posts.push_back(*p);
        }
        break;
      case Entry::Kind::kKey:
        if (d.focused == 0) {
          reports.push_back(dropped(e.info, 0, {}, "aucune fenêtre n'a le focus"));
        } else {
          publish_event_locked(d, e, d.focused, e.info.action, posts, reports);
        }
        break;
      case Entry::Kind::kMotion:
        if (d.drag != Dispatcher::Drag::kNone && e.info.type == (d.drag == Dispatcher::Drag::kMouse ? Type::kMouse : Type::kTouch)) {
          call = drag_locked(d, e, reports);
        } else {
          dispatch_motion_locked(d, e, posts, reports);
        }
        break;
      case Entry::Kind::kCall:
        if (d.runtime) {
          call = std::move(e.call);
        } else {
          d.early_calls.push_back(std::move(e));
        }
        break;
      case Entry::Kind::kText:
      case Entry::Kind::kCommit:
      case Entry::Kind::kCompose:
        if (d.focused == 0 || !d.runtime) {
          reports.push_back(dropped(e.info, 0, {}, "aucune fenêtre n'a le focus"));
        } else {
          text = std::move(e);
        }
        break;
    }
    Sends sends;  // the windows of child processes (ADR-012 M2b)
    for (auto& [id, c] : d.connections) flush_remote_locked(*c, sends);
    if (!sends.empty()) {
      d.busy = true;
      guard.unlock();
      send_all(sends);
      guard.lock();
      d.busy = false;
    }
    if (!posts.empty() || text || call) {
      Runtime* rt = d.runtime;
      d.busy = true;
      guard.unlock();
      try {
        Runtime::Scope scope(*rt, "InputDispatcher");
        post_reads(*rt, posts);
        if (call) call(*rt);
        if (text && text->kind != Entry::Kind::kText) {
          const bool sent = send_to_editor(*rt, *text);
          if (sent || text->kind == Entry::Kind::kCompose) {
            InputFinished report = dropped(text->info, 0, {}, "aucun éditeur");
            report.dropped = !sent;
            report.handled = sent;
            reports.push_back(std::move(report));
            text.reset();
          }
        }
        if (text) {
          // Typed text becomes key events at the head of the queue.
          std::vector<Entry> typed = typed_entries(virtual_key_character_map(*rt).get(), *text);
          std::lock_guard<std::mutex> relock(d.lock);
          d.inbound.insert(d.inbound.begin(), typed.begin(), typed.end());
        }
      } catch (const rt::JavaThrow&) {
        log::warn("input", "exception Java pendant l'envoi d'un événement d'entrée");
      }
      guard.lock();
      d.busy = false;
    }
    guard.unlock();
    emit(reports);
    d.changed.notify_all();
    guard.lock();
  }
}

// Queues an event (under the lock) and starts the dispatcher thread.
void enqueue_locked(Dispatcher& d, Entry e) {
  d.inbound.push_back(std::move(e));
  if (!d.thread_started) {
    d.thread_started = true;
    std::thread(run_dispatcher).detach();
  }
}

// enqueueFocusEventLocked: focus events go to the head of the queue, after
// the focus events already there.
void enqueue_focus_locked(Dispatcher& d, uint64_t connection, bool has_focus) {
  Entry f;
  f.kind = Entry::Kind::kFocus;
  f.connection = connection;
  f.has_focus = has_focus;
  f.event_time = clock::monotonic_nanos();
  auto it = d.inbound.begin();
  while (it != d.inbound.end() && it->kind == Entry::Kind::kFocus) ++it;
  d.inbound.insert(it, std::move(f));
  if (!d.thread_started) {
    d.thread_started = true;
    std::thread(run_dispatcher).detach();
  }
}

// The focus follows the window list (setFocusedWindow, onFocusChangedLocked).
void update_focus_locked(Dispatcher& d) {
  int index = find_focused_window(d.windows);
  uint64_t focused = index < 0 ? 0 : d.windows[size_t(index)].connection;
  if (focused == d.focused) return;
  if (d.focused != 0) enqueue_focus_locked(d, d.focused, false);
  if (focused != 0) enqueue_focus_locked(d, focused, true);
  d.focused = focused;
}

void notify_input(Dispatcher& d) { d.changed.notify_all(); }

}  // namespace

// --- Natives -------------------------------------------------------------------------------------

void input_receiver_attached(Runtime& rt, int64_t receiver, uint64_t connection, Handle weak_receiver,
                             int64_t queue_ptr, uint32_t owner) {
  Dispatcher& d = dispatcher();
  auto weak = std::make_shared<rt::GlobalRef>(rt, weak_receiver);
  std::shared_ptr<rt::GlobalRef> previous;  // released after the lock, with the GIL
  std::vector<Post> posts;
  {
    std::lock_guard<std::mutex> guard(d.lock);
    if (!d.runtime) d.runtime = &rt;
    for (Entry& e : std::exchange(d.early_calls, {})) enqueue_locked(d, std::move(e));
    auto c = ensure_connection_locked(d, connection);
    if (c->receiver != 0) d.receivers.erase(c->receiver);
    previous = std::move(c->weak);
    c->receiver = receiver;
    c->weak = std::move(weak);
    c->queue = queue_ptr;
    c->callback_posted = false;
    c->owner = owner;
    d.receivers[receiver] = connection;
    if (!c->socket.empty()) {
      c->callback_posted = true;
      posts.push_back(Post{connection, receiver, queue_ptr});
    }
  }
  // The first process sends this connection's events here from now on.
  if (owner != 0) input_send(owner, encode_short(kInputAttach, connection));
  post_reads(rt, posts);
}

void input_receiver_disposed(Runtime&, int64_t receiver) {
  Dispatcher& d = dispatcher();
  std::vector<InputFinished> reports;
  std::shared_ptr<rt::GlobalRef> weak;  // released after the lock, with the GIL
  std::optional<std::pair<uint32_t, uint64_t>> detach;
  {
    std::lock_guard<std::mutex> guard(d.lock);
    auto c = receiver_connection_locked(d, receiver);
    d.receivers.erase(receiver);
    if (!c) return;
    abort_connection_locked(*c, "récepteur fermé", reports);
    c->receiver = 0;
    c->queue = 0;
    c->callback_posted = false;
    weak = std::move(c->weak);
    if (c->owner != 0) {  // the first process drops what it waits for (DETACH)
      detach = std::make_pair(c->owner, c->id);
      reports.clear();
      d.connections.erase(c->id);
    } else if (c->closed) {
      d.connections.erase(c->id);
    }
  }
  if (detach) input_send(detach->first, encode_short(kInputDetach, detach->second));
  notify_input(d);
  emit(reports);
}

namespace {

// finishInputEvent on a connection: the event and the earlier samples of its batch leave the wait
// queue, reported as finished (or dropped, from another process).
void finish_locked(Connection& c, uint32_t seq, bool handled, bool was_dropped, const std::string& reason,
                   std::vector<InputFinished>& reports) {
  std::vector<uint32_t> seqs{seq};
  if (auto chain = c.chains.find(seq); chain != c.chains.end()) {
    seqs.insert(seqs.begin(), chain->second.begin(), chain->second.end());
    c.chains.erase(chain);
  }
  for (uint32_t s : seqs) {
    auto it = c.wait_queue.find(s);
    if (it == c.wait_queue.end()) continue;  // dropped meanwhile
    if (!it->second.focus) {
      if (was_dropped) {
        reports.push_back(dropped(it->second.info, s, c.name, reason));
      } else {
        InputFinished r;
        r.seq = s;
        r.handled = handled;
        r.window = c.name;
        r.event = it->second.info;
        reports.push_back(std::move(r));
      }
    }
    c.wait_queue.erase(it);
  }
}

}  // namespace

void input_receiver_finished(int64_t receiver, uint32_t seq, bool handled) {
  Dispatcher& d = dispatcher();
  std::vector<InputFinished> reports;
  uint64_t connection = 0;
  uint32_t owner = 0;
  {
    std::lock_guard<std::mutex> guard(d.lock);
    auto c = receiver_connection_locked(d, receiver);
    if (!c) return;
    connection = c->id;
    owner = c->owner;
    finish_locked(*c, seq, handled, false, {}, reports);
  }
  notify_input(d);
  deliver_reports(connection, owner, reports);
}

// A message of another process (ADR-012 M2b), on its link's reader thread, without the GIL.
void input_message(uint32_t from, const std::string& payload) {
  if (payload.empty()) return;
  Dispatcher& d = dispatcher();
  Reader r{payload};
  const uint8_t kind = uint8_t(payload[0]);
  std::vector<InputFinished> reports;
  Sends sends;
  std::vector<Post> posts;
  Runtime* rt = nullptr;
  {
    std::lock_guard<std::mutex> guard(d.lock);
    const uint64_t connection = r.get<uint64_t>();
    if (!r.ok) return;
    switch (kind) {
      case kInputAttach: {  // the first process: a child's receiver reads this connection
        auto c = ensure_connection_locked(d, connection);
        c->remote_pid = from;
        flush_remote_locked(*c, sends);
        break;
      }
      case kInputDetach: {
        auto c = connection_locked(d, connection);
        if (!c || c->remote_pid != from) break;
        abort_connection_locked(*c, "récepteur fermé", reports);
        c->remote_pid = 0;
        if (c->closed && c->receiver == 0) d.connections.erase(connection);
        break;
      }
      case kInputFinished: {
        uint32_t seq = r.get<uint32_t>();
        bool handled = r.get<uint8_t>() != 0;
        bool was_dropped = r.get<uint8_t>() != 0;
        std::string reason = r.str();
        auto c = connection_locked(d, connection);
        if (!r.ok || !c || c->remote_pid != from) break;
        finish_locked(*c, seq, handled, was_dropped, reason, reports);
        break;
      }
      case kInputEvent: {  // a child: an event of the first process's dispatcher
        Message m;
        m.seq = r.get<uint32_t>();
        m.kind = Message::Kind(r.get<uint8_t>());
        m.has_focus = r.get<uint8_t>() != 0;
        m.down_time = int64_t(r.get<uint64_t>());
        m.event_time = int64_t(r.get<uint64_t>());
        InputEventInfo& e = m.info;
        e.type = Type(r.get<uint8_t>());
        e.action = int32_t(r.get<uint32_t>());
        e.x = r.get<float>();
        e.y = r.get<float>();
        e.horizontal = r.get<float>();
        e.vertical = r.get<float>();
        e.key_code = int32_t(r.get<uint32_t>());
        e.meta_state = int32_t(r.get<uint32_t>());
        e.repeat = int32_t(r.get<uint32_t>());
        e.device_id = int32_t(r.get<uint32_t>());
        e.scan_code = int32_t(r.get<uint32_t>());
        uint32_t n = r.get<uint32_t>();
        if (!r.ok || n > 100000) break;
        for (uint32_t i = 0; i < n; ++i) e.characters.push_back(char16_t(r.get<uint16_t>()));
        e.buttons = int32_t(r.get<uint32_t>());
        e.action_button = int32_t(r.get<uint32_t>());
        e.scale = r.get<float>();
        const uint8_t fingers = r.get<uint8_t>();
        if (!r.ok || fingers > kMaxPointers) break;
        for (uint8_t i = 0; i < fingers; ++i) {
          TouchPointer f;
          f.id = int32_t(r.get<uint32_t>());
          f.x = r.get<float>();
          f.y = r.get<float>();
          e.fingers.push_back(f);
        }
        m.frame_left = int32_t(r.get<uint32_t>());
        m.frame_top = int32_t(r.get<uint32_t>());
        if (!r.ok) break;
        if (m.kind == Message::Kind::kMotion) {
          Entry entry;
          entry.kind = Entry::Kind::kMotion;
          entry.info = e;
          entry.down_time = m.down_time;
          entry.event_time = m.event_time;
          InputRect frame;
          frame.left = m.frame_left;
          frame.top = m.frame_top;
          m.motion = make_motion(entry, e.action, frame);
        }
        auto c = connection_locked(d, connection);
        if (!c || c->owner != from) break;  // its receiver went away meanwhile
        c->wait_queue[m.seq] = InFlight{m.kind == Message::Kind::kFocus, m.info};
        c->socket.push_back(std::move(m));
        if (c->receiver != 0 && !c->callback_posted && d.runtime) {
          c->callback_posted = true;
          posts.push_back(Post{c->id, c->receiver, c->queue});
          rt = d.runtime;
        }
        break;
      }
      default:
        break;
    }
  }
  send_all(sends);
  if (rt) {
    // Not on the link's reader thread: waiting there for the runtime could block the Binder
    // reply its holder waits for.
    std::thread([rt, posts = std::move(posts)] {
      try {
        Runtime::Scope scope(*rt, "InputIPC");
        post_reads(*rt, posts);
      } catch (const rt::JavaThrow&) {
        log::warn("input", "exception Java pendant la remise d'un événement d'un autre processus");
      }
    }).detach();
  }
  notify_input(d);
  emit(reports);
}

// A linked process ended: the connections its receivers read drop what they wait for.
void input_peer_died(uint32_t pid) {
  Dispatcher& d = dispatcher();
  std::vector<InputFinished> reports;
  {
    std::lock_guard<std::mutex> guard(d.lock);
    for (auto& [id, c] : d.connections) {
      if (c->remote_pid != pid) continue;
      abort_connection_locked(*c, "processus de la fenêtre mort", reports);
      c->remote_pid = 0;
    }
  }
  notify_input(d);
  emit(reports);
}

bool input_receiver_consume_batch(Runtime& rt, int64_t receiver, int64_t) {
  return consume_events(rt, receiver, true);
}

bool input_receiver_probably_has_input(int64_t receiver) {
  Dispatcher& d = dispatcher();
  std::lock_guard<std::mutex> guard(d.lock);
  auto c = receiver_connection_locked(d, receiver);
  return c && (!c->socket.empty() || c->batch);
}

void register_input_windows(rt::NativeRegistry& r) {
  const char* iw = "Laa/host/services/InputWindows;";
  // InputMonitor.updateInputWindowsLw: the windows from the top, as parallel
  // arrays (their server channel, title, then 12 values each: type, flags,
  // frame, touchable region bounds, visible, focusable).
  r.bind(iw, "nativeSetInputWindows", "([Landroid/view/InputChannel;[Ljava/lang/String;[I)V",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (a.h(0) == kNull || a.h(1) == kNull || a.h(2) == kNull) rt.throw_npe("fenêtres");
           constexpr int32_t kStride = 12;
           rt::ArrayObject& channels = rt.array(a.h(0), "InputChannel[]");
           rt::ArrayObject& names = rt.array(a.h(1), "String[]");
           rt::ArrayObject& values = rt.array(a.h(2), "int[]");
           if (names.length != channels.length || values.length != channels.length * kStride) {
             rt.throw_new("Ljava/lang/IllegalArgumentException;", "[AnyAndroid] fenêtres d'entrée incohérentes");
           }
           std::vector<InputWindow> windows;
           for (uint32_t i = 0; i < channels.length; i++) {
             Handle channel, name;
             std::memcpy(&channel, channels.data.data() + size_t(i) * 4, 4);
             std::memcpy(&name, names.data.data() + size_t(i) * 4, 4);
             int32_t v[kStride];
             std::memcpy(v, values.data.data() + size_t(i) * kStride * 4, sizeof v);
             InputWindow w;
             w.connection = input_channel_connection(rt, channel);
             if (w.connection == 0) continue;
             if (name != kNull) w.name = rt.string_utf8(name);
             w.type = v[0];
             w.layout_flags = v[1];
             w.frame = {v[2], v[3], v[4], v[5]};
             w.touchable = {v[6], v[7], v[8], v[9]};
             w.visible = v[10] != 0;
             w.focusable = v[11] != 0;
             windows.push_back(std::move(w));
           }
           Dispatcher& d = dispatcher();
           {
             std::lock_guard<std::mutex> guard(d.lock);
             if (!d.runtime) d.runtime = &rt;
             for (const InputWindow& w : windows) ensure_connection_locked(d, w.connection)->name = w.name;
             d.windows = std::move(windows);
             if (d.hovered != 0 && !window_locked(d, d.hovered)) d.hovered = 0;
             update_focus_locked(d);
           }
           notify_input(d);
           return 0;
         }, S::kPartial, "fenêtres d'entrée sans occultation ni découpage des gestes");
  // InputManagerService.startDragAndDrop (transferTouchGesture): the gesture of the window's one finger, or of the mouse,
  // is cancelled for it and goes to DragDrop.onMotion. False when the window has no such gesture.
  r.bind(iw, "nativeStartDrag", "(Landroid/view/InputChannel;)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const uint64_t connection = input_channel_connection(rt, a.h(0));
    Dispatcher& d = dispatcher();
    std::vector<Post> posts;
    std::vector<InputFinished> reports;
    Sends sends;
    {
      std::lock_guard<std::mutex> guard(d.lock);
      if (connection == 0 || d.drag != Dispatcher::Drag::kNone) return rt::ret_bool(false);
      const bool touch = d.touch_target == connection && d.touch_last.info.fingers.size() <= 1;
      if (!touch && d.mouse_target != connection) return rt::ret_bool(false);
      Entry last = touch ? d.touch_last : d.mouse_last;
      last.info.action_button = 0;
      last.event_time = clock::monotonic_nanos();
      d.drag = touch ? Dispatcher::Drag::kTouch : Dispatcher::Drag::kMouse;
      d.drag_pointer = last.info.fingers.empty() ? 0 : last.info.fingers[0].id;
      (touch ? d.touch_target : d.mouse_target) = 0;
      publish_event_locked(d, last, connection, kMotionActionCancel, posts, reports);
      if (auto c = connection_locked(d, connection)) flush_remote_locked(*c, sends);
    }
    send_all(sends);
    post_reads(rt, posts);
    notify_input(d);
    emit(reports);
    return rt::ret_bool(true);
  });
  r.bind(iw, "nativeStopDrag", "()V", [](Runtime&, NativeArgs&) -> uint64_t {
    Dispatcher& d = dispatcher();
    std::lock_guard<std::mutex> guard(d.lock);
    d.drag = Dispatcher::Drag::kNone;
    return 0;
  });
  // InputManagerService.removeInputChannel: the window is gone; what its
  // connection holds is dropped.
  r.bind(iw, "nativeRemoveInputChannel", "(Landroid/view/InputChannel;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    uint64_t connection = input_channel_connection(rt, a.h(0));
    if (connection == 0) return 0;
    Dispatcher& d = dispatcher();
    std::vector<InputFinished> reports;
    std::shared_ptr<Connection> erased;  // its GlobalRef released after the lock, with the GIL
    {
      std::lock_guard<std::mutex> guard(d.lock);
      auto c = connection_locked(d, connection);
      if (!c) return 0;
      abort_connection_locked(*c, "fenêtre retirée", reports);
      c->closed = true;
      if (d.touch_target == connection) d.touch_target = 0;
      if (d.mouse_target == connection) d.mouse_target = 0;
      if (d.hovered == connection) d.hovered = 0;
      if (c->receiver == 0) {
        erased = c;
        d.connections.erase(connection);
      }
    }
    notify_input(d);
    emit(reports);
    return 0;
  });
}

// --- Host side --------------------------------------------------------------------------------

void inject_touch(TouchAction action, float x, float y) {
  Entry e;
  e.kind = Entry::Kind::kMotion;
  e.info.type = Type::kTouch;
  e.info.action = int32_t(action);
  e.info.x = x;
  e.info.y = y;
  e.event_time = clock::monotonic_nanos();
  Dispatcher& d = dispatcher();
  {
    std::lock_guard<std::mutex> guard(d.lock);
    if (action == TouchAction::kDown) d.gesture_down_time = e.event_time;
    e.down_time = d.gesture_down_time.value_or(e.event_time);
    if (action == TouchAction::kUp || action == TouchAction::kCancel) d.gesture_down_time.reset();
    enqueue_locked(d, std::move(e));
  }
  notify_input(d);
}

namespace {

void inject_key_of(int32_t device_id, int32_t key_code, int32_t scan_code, bool down, int32_t meta_state, int32_t repeat) {
  Entry e;
  e.kind = Entry::Kind::kKey;
  e.info.type = Type::kKey;
  e.info.action = down ? kKeyActionDown : kKeyActionUp;
  e.info.key_code = key_code;
  e.info.device_id = device_id;
  e.info.scan_code = scan_code;
  e.info.meta_state = meta_state;
  e.info.repeat = down && repeat > 0 ? repeat : 0;
  e.event_time = clock::monotonic_nanos();
  Dispatcher& d = dispatcher();
  {
    std::lock_guard<std::mutex> guard(d.lock);
    const std::pair<int32_t, int32_t> key(device_id, key_code);
    auto held = d.key_down_times.find(key);
    if (down) {
      // An auto-repeated down keeps the time of the first one.
      if (e.info.repeat == 0 || held == d.key_down_times.end()) {
        held = d.key_down_times.insert_or_assign(key, e.event_time).first;
      }
      e.down_time = held->second;
    } else {
      e.down_time = held != d.key_down_times.end() ? held->second : e.event_time;
      if (held != d.key_down_times.end()) d.key_down_times.erase(held);
    }
    enqueue_locked(d, std::move(e));
  }
  notify_input(d);
}

// UncapturedGestureConverter: an event of the two fingers of a pinch around the mouse, the first one alone when it comes
// down and goes up.
void pinch_event_locked(Dispatcher& d, int32_t action, size_t fingers, float scale, int32_t meta_state) {
  const TouchPointer pair[2] = {{0, d.mouse_x - d.pinch_separation / 2, d.mouse_y},
                                {1, d.mouse_x + d.pinch_separation / 2, d.mouse_y}};
  Entry e;
  e.kind = Entry::Kind::kMotion;
  e.info.type = Type::kPinch;
  e.info.action = action;
  e.info.x = d.mouse_x;
  e.info.y = d.mouse_y;
  e.info.fingers.assign(pair, pair + fingers);
  e.info.scale = scale;
  e.info.meta_state = meta_state;
  e.info.device_id = kHostMouse;
  e.event_time = clock::monotonic_nanos();
  e.down_time = d.mouse_down_time;
  enqueue_locked(d, std::move(e));
}

constexpr int32_t kSecondFinger = 1 << kMotionActionPointerIndexShift;

void end_pinch_locked(Dispatcher& d, int32_t meta_state) {
  if (d.pinch_separation == 0) return;
  pinch_event_locked(d, kMotionActionPointerUp | kSecondFinger, 2, 1, meta_state);
  pinch_event_locked(d, kMotionActionUp, 1, 1, meta_state);
  d.pinch_separation = 0;
  d.mouse_inside = false;  // so that the mouse hovers again wherever it is
}

// CursorInputMapper::sync: the events of the mouse's new position and buttons, in Android's order. A held primary,
// secondary or tertiary button is an ACTION_DOWN.
void mouse_sync_locked(Dispatcher& d, float x, float y, int32_t buttons, int32_t meta_state, float horizontal,
                       float vertical) {
  constexpr int32_t kPointerButtons = 1 | 2 | 4;  // BUTTON_PRIMARY, SECONDARY, TERTIARY
  buttons &= kPointerButtons;                      // Back and Forward are keys
  end_pinch_locked(d, meta_state);
  const int64_t now = clock::monotonic_nanos();
  const int32_t last = d.mouse_buttons;
  const bool was_down = last != 0, down = buttons != 0;
  const bool moved = !d.mouse_inside || x != d.mouse_x || y != d.mouse_y;
  const bool scrolled = horizontal != 0 || vertical != 0;
  if (!was_down && down) d.mouse_down_time = now;
  const auto add = [&](int32_t action, int32_t state, int32_t action_button) {
    Entry e;
    e.kind = Entry::Kind::kMotion;
    e.info.type = Type::kMouse;
    e.info.action = action;
    e.info.x = x;
    e.info.y = y;
    e.info.buttons = state;
    e.info.action_button = action_button;
    e.info.meta_state = meta_state;
    e.info.device_id = kHostMouse;
    e.event_time = now;
    e.down_time = d.mouse_down_time;
    if (action == kMotionActionScroll) {
      e.info.type = Type::kScroll;
      e.info.horizontal = horizontal;
      e.info.vertical = vertical;
    }
    enqueue_locked(d, std::move(e));
  };
  if (moved || scrolled) add(was_down ? kMotionActionMove : kMotionActionHoverMove, last, 0);
  int32_t state = last;
  for (int32_t b = 1; b <= 4; b <<= 1) {
    if (!(last & ~buttons & b)) continue;
    state &= ~b;
    add(kMotionActionButtonRelease, state, b);
  }
  if (was_down != down) add(down ? kMotionActionDown : kMotionActionUp, buttons, 0);
  for (int32_t b = 1; b <= 4; b <<= 1) {
    if (!(buttons & ~last & b)) continue;
    state |= b;
    add(kMotionActionButtonPress, state, b);
  }
  if (was_down && !down) add(kMotionActionHoverMove, buttons, 0);
  if (scrolled) add(kMotionActionScroll, buttons, 0);
  d.mouse_x = x;
  d.mouse_y = y;
  d.mouse_buttons = buttons;
  d.mouse_inside = true;
}

}  // namespace

void inject_mouse(float x, float y, int32_t buttons, int32_t meta_state) {
  Dispatcher& d = dispatcher();
  {
    std::lock_guard<std::mutex> guard(d.lock);
    mouse_sync_locked(d, x, y, buttons, meta_state, 0, 0);
  }
  notify_input(d);
}

void inject_mouse_leave() {
  Dispatcher& d = dispatcher();
  {
    std::lock_guard<std::mutex> guard(d.lock);
    end_pinch_locked(d, 0);  // the hover is already over then
    if (d.mouse_inside) {
      Entry e;
      e.kind = Entry::Kind::kMotion;
      e.info.type = Type::kMouse;
      e.info.action = d.mouse_buttons != 0 ? kMotionActionCancel : kMotionActionHoverExit;
      e.info.x = d.mouse_x;
      e.info.y = d.mouse_y;
      e.info.device_id = kHostMouse;
      e.event_time = clock::monotonic_nanos();
      e.down_time = d.mouse_down_time;
      enqueue_locked(d, std::move(e));
    }
    d.mouse_inside = false;
    d.mouse_buttons = 0;
  }
  notify_input(d);
}

void inject_pinch(float x, float y, float scale, int32_t meta_state) {
  if (!(scale > 0)) return;
  Dispatcher& d = dispatcher();
  {
    std::lock_guard<std::mutex> guard(d.lock);
    if (d.mouse_buttons != 0) return;  // the mouse holds something
    if (d.pinch_separation == 0) {
      d.mouse_x = x;
      d.mouse_y = y;
      d.mouse_inside = true;
      d.mouse_down_time = clock::monotonic_nanos();
      d.pinch_separation = kPinchSeparation;
      pinch_event_locked(d, kMotionActionDown, 1, 1, meta_state);
      pinch_event_locked(d, kMotionActionPointerDown | kSecondFinger, 2, 1, meta_state);
    }
    d.pinch_separation *= scale;
    pinch_event_locked(d, kMotionActionMove, 2, scale, meta_state);
  }
  notify_input(d);
}

void inject_pinch_end() {
  Dispatcher& d = dispatcher();
  {
    std::lock_guard<std::mutex> guard(d.lock);
    if (d.pinch_separation == 0) return;
    const float x = d.mouse_x, y = d.mouse_y;
    mouse_sync_locked(d, x, y, 0, 0, 0, 0);  // ends the pinch, then hovers (endPinch, enterHover)
  }
  notify_input(d);
}

void inject_fingers(int32_t action, std::vector<TouchPointer> fingers) {
  if (fingers.empty() || fingers.size() > kMaxPointers) return;
  const size_t index = size_t(action >> kMotionActionPointerIndexShift) & 0xFF;
  const TouchPointer& changed = fingers[index < fingers.size() ? index : 0];
  Entry e;
  e.kind = Entry::Kind::kMotion;
  e.info.type = Type::kTouch;
  e.info.action = action;
  e.info.x = changed.x;
  e.info.y = changed.y;
  e.info.fingers = std::move(fingers);
  e.event_time = clock::monotonic_nanos();
  Dispatcher& d = dispatcher();
  {
    std::lock_guard<std::mutex> guard(d.lock);
    if (action == kMotionActionDown) d.gesture_down_time = e.event_time;
    e.down_time = d.gesture_down_time.value_or(e.event_time);
    if (action == kMotionActionUp || action == kMotionActionCancel) d.gesture_down_time.reset();
    enqueue_locked(d, std::move(e));
  }
  notify_input(d);
}

void inject_key(int32_t key_code, bool down, int32_t meta_state, int32_t repeat) {
  inject_key_of(kVirtualKeyboard, key_code, 0, down, meta_state, repeat);
}

void inject_host_key(int32_t key_code, int32_t scan_code, bool down, int32_t meta_state, int32_t repeat) {
  inject_key_of(kHostKeyboard, key_code, scan_code, down, meta_state, repeat);
}

void set_host_keyboard(std::string overlay) {
  // After the keys typed with the previous layout.
  if (keep_host_keyboard(std::move(overlay))) run_on_dispatcher(host_keyboard_changed);
}

void run_on_dispatcher(std::function<void(Runtime&)> call) {
  Entry e;
  e.kind = Entry::Kind::kCall;
  e.call = std::move(call);
  Dispatcher& d = dispatcher();
  {
    std::lock_guard<std::mutex> guard(d.lock);
    enqueue_locked(d, std::move(e));
  }
  notify_input(d);
}

namespace {

void enqueue_text(Entry e, std::u16string text) {
  e.info.type = Type::kCharacters;
  e.info.action = kKeyActionMultiple;
  e.info.characters = std::move(text);
  e.event_time = e.down_time = clock::monotonic_nanos();
  Dispatcher& d = dispatcher();
  {
    std::lock_guard<std::mutex> guard(d.lock);
    enqueue_locked(d, std::move(e));
  }
  notify_input(d);
}

}  // namespace

void inject_text(std::u16string text) {
  if (text.empty()) return;
  Entry e;
  e.kind = Entry::Kind::kText;
  enqueue_text(std::move(e), std::move(text));
}

void commit_text(std::u16string text) {
  if (text.empty()) return;
  Entry e;
  e.kind = Entry::Kind::kCommit;
  enqueue_text(std::move(e), std::move(text));
}

void compose_text(std::u16string text, int32_t caret, int32_t target_start, int32_t target_end) {
  const int32_t length = int32_t(text.size());
  Entry e;
  e.kind = Entry::Kind::kCompose;
  e.caret = std::clamp(caret, 0, length);
  e.target_start = std::clamp(target_start, 0, length);
  e.target_end = std::clamp(target_end, e.target_start, length);
  enqueue_text(std::move(e), std::move(text));
}

void input_method_text_done(uint32_t token) {
  Dispatcher& d = dispatcher();
  {
    std::lock_guard<std::mutex> guard(d.lock);
    if (int32_t(token - d.texts_done) > 0) d.texts_done = token;
  }
  d.changed.notify_all();
}

void inject_scroll(float x, float y, float horizontal, float vertical, int32_t meta_state) {
  Dispatcher& d = dispatcher();
  {
    std::lock_guard<std::mutex> guard(d.lock);
    mouse_sync_locked(d, x, y, d.mouse_buttons, meta_state, horizontal, vertical);
  }
  notify_input(d);
}

void set_input_finished_listener(std::function<void(const InputFinished&)> listener) {
  Dispatcher& d = dispatcher();
  std::lock_guard<std::mutex> guard(d.lock);
  d.listener = listener ? std::make_shared<std::function<void(const InputFinished&)>>(std::move(listener)) : nullptr;
}

bool wait_for_input_idle(int64_t timeout_ms) {
  Dispatcher& d = dispatcher();
  std::unique_lock<std::mutex> guard(d.lock);
  return d.changed.wait_for(guard, std::chrono::milliseconds(timeout_ms),
                            [&] { return d.inbound.empty() && !d.busy && !any_unfinished_locked(d); });
}

}  // namespace aa::bridge
