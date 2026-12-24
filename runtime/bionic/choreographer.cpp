// libandroid's AChoreographer (libs/nativedisplay/AChoreographer.cpp and libs/gui/Choreographer.cpp
// at android-17.0.0_r1): one per thread that has a looper, whose callbacks run on that thread at the
// next vsync, from ALooper_pollOnce or, for a thread with a Java Looper, from its MessageQueue. The
// vsync is the Java Choreographer's: 60 Hz on the monotonic clock (Process::vsync_period).

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include "bionic/internal.h"
#include "common/clock.h"

namespace aa::bionic {

namespace {

struct FrameData;
using FrameCallback = void(AA_SYSV*)(int64_t frame_time, void* data);  // long is 64 bits: both kinds
using VsyncCallback = void(AA_SYSV*)(const FrameData* frame, void* data);
using RateCallback = void(AA_SYSV*)(int64_t vsync_period, void* data);

constexpr size_t kTimelinesCapacity = 7;  // VsyncEventData::kFrameTimelinesCapacity

struct Choreographer {
  struct Posted {
    FrameCallback frame = nullptr;
    VsyncCallback vsync = nullptr;
    void* data = nullptr;
  };
  struct Rate {
    RateCallback callback;
    void* data;
    bool told;
  };
  void* looper = nullptr;
  std::mutex lock;
  std::multimap<int64_t, Posted> posted;  // by due time, in the order of the posts for the same one
  std::vector<Rate> rates;
  bool waiting = false;  // for a vsync already asked for
  int64_t last_id = 0;
  std::atomic<bool> in_callback{false};
};

struct FrameData {
  const Choreographer* choreographer;
  int64_t time, vsync_id, presentation, deadline;
};

// The callbacks due before now, at the vsync `time`. One posted by a callback waits for the next.
void dispatch(Choreographer* c, int64_t time) {
  std::vector<Choreographer::Posted> due;
  int64_t id;
  {
    std::lock_guard<std::mutex> guard(c->lock);
    c->waiting = false;
    id = ++c->last_id;
    const auto end = c->posted.lower_bound(clock::monotonic_nanos());
    for (auto it = c->posted.begin(); it != end; it = c->posted.erase(it)) due.push_back(it->second);
  }
  const int64_t next = time + process().vsync_period;
  for (const Choreographer::Posted& p : due) {
    if (p.vsync) {
      const FrameData frame{c, time, id, next, next};
      c->in_callback = true;
      p.vsync(&frame, p.data);
      c->in_callback = false;
    } else {
      p.frame(time, p.data);
    }
  }
}

void schedule_vsync(Choreographer* c) {
  {
    std::lock_guard<std::mutex> guard(c->lock);
    if (c->waiting) return;
    c->waiting = true;
  }
  const int64_t period = process().vsync_period;
  const int64_t next = (clock::monotonic_nanos() / period + 1) * period;
  if (!run_on_looper(c->looper, next, [c, next] { dispatch(c, next); })) {  // its thread ended
    std::lock_guard<std::mutex> guard(c->lock);
    c->waiting = false;
  }
}

void post(Choreographer* c, Choreographer::Posted p, int64_t delay_ms) {
  const int64_t now = clock::monotonic_nanos(), due = now + delay_ms * 1000000;
  {
    std::lock_guard<std::mutex> guard(c->lock);
    c->posted.emplace(due, p);
  }
  if (due <= now) {
    schedule_vsync(c);
  } else {  // Choreographer::scheduleCallbacks, once due
    run_on_looper(c->looper, due, [c] { schedule_vsync(c); });
  }
}

Choreographer* AA_SYSV ch_instance() {
  // Not freed when its thread ends: another thread may still post to it, as with its looper.
  thread_local Choreographer* mine = nullptr;
  if (mine) return mine;
  void* looper = looper_for_thread();
  if (!looper) {
    shim_log(5 /* WARN */, "Choreographer", "No looper prepared for thread");
    return nullptr;
  }
  mine = new Choreographer;
  mine->looper = looper;
  return mine;
}

void AA_SYSV ch_post(Choreographer* c, FrameCallback callback, void* data) { post(c, {callback, nullptr, data}, 0); }
void AA_SYSV ch_post_delayed(Choreographer* c, FrameCallback callback, void* data, int64_t delay_ms) {
  post(c, {callback, nullptr, data}, delay_ms);
}
void AA_SYSV ch_post_delayed64(Choreographer* c, FrameCallback callback, void* data, uint32_t delay_ms) {
  post(c, {callback, nullptr, data}, delay_ms);
}
void AA_SYSV ch_post_vsync(Choreographer* c, VsyncCallback callback, void* data) { post(c, {nullptr, callback, data}, 0); }

// The refresh rate never changes here: each callback is told the period once, on the thread of the
// choreographer.
void AA_SYSV ch_register_rate(Choreographer* c, RateCallback callback, void* data) {
  {
    std::lock_guard<std::mutex> guard(c->lock);
    for (const auto& r : c->rates) {
      if (r.callback == callback && r.data == data) return;
    }
    c->rates.push_back({callback, data, false});
  }
  run_on_looper(c->looper, 0, [c] {
    std::vector<Choreographer::Rate> untold;
    {
      std::lock_guard<std::mutex> guard(c->lock);
      for (auto& r : c->rates) {
        if (!std::exchange(r.told, true)) untold.push_back(r);
      }
    }
    for (const auto& r : untold) r.callback(process().vsync_period, r.data);
  });
}
void AA_SYSV ch_unregister_rate(Choreographer* c, RateCallback callback, void* data) {
  std::lock_guard<std::mutex> guard(c->lock);
  std::erase_if(c->rates, [&](const Choreographer::Rate& r) { return r.callback == callback && r.data == data; });
}

const FrameData& checked(const FrameData* d) {
  if (!d->choreographer->in_callback) fatal("Data is only valid in callback");
  return *d;
}
int64_t AA_SYSV fd_time(const FrameData* d) { return checked(d).time; }
size_t AA_SYSV fd_length(const FrameData* d) { return checked(d), 1; }
size_t AA_SYSV fd_preferred(const FrameData* d) { return checked(d), 0; }
// One timeline, the next vsync's; the other places of the array are empty.
template <int64_t FrameData::*Field>
int64_t AA_SYSV fd_timeline(const FrameData* d, size_t index) {
  const FrameData& frame = checked(d);
  if (index >= kTimelinesCapacity) fatal("Index out of bounds");
  return index == 0 ? frame.*Field : 0;
}

}  // namespace

void add_choreographer(Table& t) {
  t["AChoreographer_getInstance"] = addr(&ch_instance);
  t["AChoreographer_postFrameCallback"] = addr(&ch_post);
  t["AChoreographer_postFrameCallback64"] = addr(&ch_post);
  t["AChoreographer_postFrameCallbackDelayed"] = addr(&ch_post_delayed);
  t["AChoreographer_postFrameCallbackDelayed64"] = addr(&ch_post_delayed64);
  t["AChoreographer_postVsyncCallback"] = addr(&ch_post_vsync);
  t["AChoreographer_registerRefreshRateCallback"] = addr(&ch_register_rate);
  t["AChoreographer_unregisterRefreshRateCallback"] = addr(&ch_unregister_rate);
  t["AChoreographerFrameCallbackData_getFrameTimeNanos"] = addr(&fd_time);
  t["AChoreographerFrameCallbackData_getFrameTimelinesLength"] = addr(&fd_length);
  t["AChoreographerFrameCallbackData_getPreferredFrameTimelineIndex"] = addr(&fd_preferred);
  t["AChoreographerFrameCallbackData_getFrameTimelineVsyncId"] = addr(&fd_timeline<&FrameData::vsync_id>);
  t["AChoreographerFrameCallbackData_getFrameTimelineExpectedPresentationTimeNanos"] =
      addr(&fd_timeline<&FrameData::presentation>);
  t["AChoreographerFrameCallbackData_getFrameTimelineDeadlineNanos"] = addr(&fd_timeline<&FrameData::deadline>);
}

}  // namespace aa::bionic
