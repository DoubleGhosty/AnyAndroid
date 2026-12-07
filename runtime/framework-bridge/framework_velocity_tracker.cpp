// android.view.VelocityTracker natives (core/jni/android_view_VelocityTracker.cpp)
// over a port of libinput's VelocityTracker (frameworks/native
// libs/input/VelocityTracker.cpp, android-17.0.0_r1): per-axis strategies (LSQ2
// for X and Y, impulse for AXIS_SCROLL as deltas), the 40 ms "pointer stopped"
// rule, history of 20 samples within each strategy's horizon, the
// least-squares fit by QR decomposition (the closed form for unweighted degree
// 2), the delta/central/recent weightings, the integrating and legacy
// strategies, the impulse strategy's kinetic energy, and the clamping of
// getComputedVelocity. Fling, scroll and swipe speeds come from here.
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <vector>

#include "common/log.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/motion_event.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

using nsecs_t = int64_t;

constexpr int32_t kAxisXv = 0, kAxisYv = 1, kAxisScroll = 26;  // MotionEvent.AXIS_*
constexpr int32_t kActionDown = 0, kActionUp = 1, kActionMove = 2, kActionCancel = 3, kActionPointerDown = 5,
                  kActionPointerUp = 6, kActionHoverMove = 7, kActionScroll = 8, kActionHoverEnter = 9;
constexpr uint32_t kFlagCanceled = 0x20;  // AMOTION_EVENT_FLAG_CANCELED
constexpr int32_t kMaxPointerId = 31;
constexpr size_t kMaxDegree = 4;
constexpr size_t kHistorySize = 20;
constexpr float kSecondsPerNano = 1E-9f;
constexpr nsecs_t kAssumePointerStoppedTime = 40 * 1000000LL;

// VelocityTracker::Strategy (IInputConstants.VELOCITY_TRACKER_STRATEGY_*).
enum Strategy : int32_t {
  kDefault = -1, kImpulse = 0, kLsq1 = 1, kLsq2 = 2, kLsq3 = 3, kWlsq2Delta = 4, kWlsq2Central = 5,
  kWlsq2Recent = 6, kInt1 = 7, kInt2 = 8, kLegacy = 9,
};

struct Movement {
  nsecs_t event_time;
  float position;
};

class StrategyBase {
 public:
  virtual ~StrategyBase() = default;
  virtual void clear_pointer(int32_t pointer_id) = 0;
  virtual void add_movement(nsecs_t event_time, int32_t pointer_id, float position) = 0;
  virtual std::optional<float> velocity(int32_t pointer_id) const = 0;
};

// AccumulatingVelocityTrackerStrategy: a ring buffer of 20 samples per pointer.
class Accumulating : public StrategyBase {
 public:
  Accumulating(nsecs_t horizon, bool maintain_horizon) : horizon_(horizon), maintain_(maintain_horizon) {}
  void clear_pointer(int32_t pointer_id) override { movements_.erase(pointer_id); }
  void add_movement(nsecs_t event_time, int32_t pointer_id, float position) override {
    auto& m = movements_[pointer_id];
    if (!m.empty() && m.back().event_time == event_time) m.pop_back();
    m.push_back({event_time, position});
    if (m.size() > kHistorySize) m.pop_front();  // RingBuffer::pushBack when full
    if (maintain_) {
      while (event_time - m.front().event_time > horizon_) m.pop_front();
    }
  }

 protected:
  std::map<int32_t, std::deque<Movement>> movements_;
  nsecs_t horizon_;
  bool maintain_;
};

float vector_dot(const float* a, const float* b, size_t m) {
  float r = 0;
  for (size_t i = 0; i < m; i++) r += a[i] * b[i];
  return r;
}

float vector_norm(const float* a, size_t m) {
  float r = 0;
  for (size_t i = 0; i < m; i++) r += a[i] * a[i];
  return sqrtf(r);
}

// solveLeastSquares: weighted fit of degree n-1 by Gram-Schmidt QR; returns b[1].
std::optional<float> solve_least_squares(const std::vector<float>& x, const std::vector<float>& y,
                                         const std::vector<float>& w, uint32_t n) {
  const size_t m = x.size();
  std::vector<std::vector<float>> a(n, std::vector<float>(m)), q(n, std::vector<float>(m));
  std::vector<std::vector<float>> r(n, std::vector<float>(n));
  for (size_t h = 0; h < m; h++) {
    a[0][h] = w[h];
    for (uint32_t i = 1; i < n; i++) a[i][h] = a[i - 1][h] * x[h];
  }
  for (uint32_t j = 0; j < n; j++) {
    for (size_t h = 0; h < m; h++) q[j][h] = a[j][h];
    for (uint32_t i = 0; i < j; i++) {
      float dot = vector_dot(q[j].data(), q[i].data(), m);
      for (size_t h = 0; h < m; h++) q[j][h] -= dot * q[i][h];
    }
    float norm = vector_norm(q[j].data(), m);
    if (norm < 0.000001f) return std::nullopt;
    float inv = 1.0f / norm;
    for (size_t h = 0; h < m; h++) q[j][h] *= inv;
    for (uint32_t i = 0; i < n; i++) r[j][i] = i < j ? 0 : vector_dot(q[j].data(), a[i].data(), m);
  }
  std::vector<float> wy(m);
  for (size_t h = 0; h < m; h++) wy[h] = y[h] * w[h];
  std::array<float, kMaxDegree + 1> b{};
  for (uint32_t i = n; i != 0;) {
    i--;
    b[i] = vector_dot(q[i].data(), wy.data(), m);
    for (uint32_t j = n - 1; j > i; j--) b[i] -= r[i][j] * b[j];
    b[i] /= r[i][i];
  }
  return b[1];
}

class LeastSquares : public Accumulating {
 public:
  enum class Weighting { kNone, kDelta, kCentral, kRecent };
  explicit LeastSquares(uint32_t degree, Weighting weighting = Weighting::kNone)
      : Accumulating(100 * 1000000LL, true), degree_(degree), weighting_(weighting) {}

  std::optional<float> velocity(int32_t pointer_id) const override {
    auto it = movements_.find(pointer_id);
    if (it == movements_.end() || it->second.empty()) return std::nullopt;
    const auto& mv = it->second;
    size_t size = mv.size();
    uint32_t degree = degree_;
    if (degree > size - 1) degree = uint32_t(size - 1);
    if (degree == 0) return std::nullopt;
    if (degree == 2 && weighting_ == Weighting::kNone) return unweighted_deg2(mv);
    std::vector<float> positions, w, time;
    const Movement& newest = mv[size - 1];
    for (size_t k = size; k-- > 0;) {
      nsecs_t age = newest.event_time - mv[k].event_time;
      positions.push_back(mv[k].position);
      w.push_back(weight(mv, uint32_t(k)));
      time.push_back(float(-age) * 0.000000001f);
    }
    return solve_least_squares(time, positions, w, degree + 1);
  }

 private:
  static std::optional<float> unweighted_deg2(const std::deque<Movement>& mv) {
    float sxi = 0, sxiyi = 0, syi = 0, sxi2 = 0, sxi3 = 0, sxi2yi = 0, sxi4 = 0;
    const size_t count = mv.size();
    const Movement& newest = mv[count - 1];
    for (size_t i = 0; i < count; i++) {
      nsecs_t age = newest.event_time - mv[i].event_time;
      float xi = float(-age) * kSecondsPerNano;
      float yi = mv[i].position;
      float xi2 = xi * xi, xi3 = xi2 * xi, xi4 = xi3 * xi;
      sxi += xi;
      sxi2 += xi2;
      sxiyi += xi * yi;
      sxi2yi += xi2 * yi;
      syi += yi;
      sxi3 += xi3;
      sxi4 += xi4;
    }
    float n = float(count);
    float sxx = sxi2 - sxi * sxi / n;
    float sxy = sxiyi - sxi * syi / n;
    float sxx2 = sxi3 - sxi * sxi2 / n;
    float sx2y = sxi2yi - sxi2 * syi / n;
    float sx2x2 = sxi4 - sxi2 * sxi2 / n;
    float denominator = sxx * sx2x2 - sxx2 * sxx2;
    if (denominator == 0) return std::nullopt;
    return (sxy * sx2x2 - sx2y * sxx2) / denominator;
  }

  float weight(const std::deque<Movement>& mv, uint32_t index) const {
    size_t size = mv.size();
    switch (weighting_) {
      case Weighting::kDelta: {
        if (index == size - 1) return 1.0f;
        float delta = float(mv[index + 1].event_time - mv[index].event_time) * 0.000001f;
        if (delta < 0) return 0.5f;
        if (delta < 10) return float(0.5f + delta * 0.05);
        return 1.0f;
      }
      case Weighting::kCentral: {
        float age = float(mv[size - 1].event_time - mv[index].event_time) * 0.000001f;
        if (age < 0) return 0.5f;
        if (age < 10) return float(0.5f + age * 0.05);
        if (age < 50) return 1.0f;
        if (age < 60) return float(0.5f + (60 - age) * 0.05);
        return 0.5f;
      }
      case Weighting::kRecent: {
        float age = float(mv[size - 1].event_time - mv[index].event_time) * 0.000001f;
        if (age < 50) return 1.0f;
        if (age < 100) return 0.5f + (100 - age) * 0.01f;
        return 0.5f;
      }
      case Weighting::kNone:
      default:
        return 1.0f;
    }
  }

  uint32_t degree_;
  Weighting weighting_;
};

class Integrating : public StrategyBase {
 public:
  explicit Integrating(uint32_t degree) : degree_(degree) {}
  void clear_pointer(int32_t pointer_id) override { bits_ &= ~(1u << pointer_id); }
  void add_movement(nsecs_t event_time, int32_t pointer_id, float position) override {
    State& s = state_[size_t(pointer_id)];
    if (bits_ & (1u << pointer_id)) {
      update(s, event_time, position);
    } else {
      s = State{event_time, position, 0, 0, 0};
    }
    bits_ |= 1u << pointer_id;
  }
  std::optional<float> velocity(int32_t pointer_id) const override {
    if (bits_ & (1u << pointer_id)) return state_[size_t(pointer_id)].vel;
    return std::nullopt;
  }

 private:
  struct State {
    nsecs_t update_time;
    float pos;
    float vel;
    float accel;
    uint32_t degree;
  };
  void update(State& s, nsecs_t event_time, float pos) const {
    const nsecs_t kMinTimeDelta = 2 * 1000000LL;
    const float kFilterTimeConstant = 0.010f;
    if (event_time <= s.update_time + kMinTimeDelta) return;
    float dt = float(event_time - s.update_time) * 0.000000001f;
    s.update_time = event_time;
    float vel = (pos - s.pos) / dt;
    if (s.degree == 0) {
      s.vel = vel;
      s.degree = 1;
    } else {
      float alpha = dt / (kFilterTimeConstant + dt);
      if (degree_ == 1) {
        s.vel += (vel - s.vel) * alpha;
      } else {
        float accel = (vel - s.vel) / dt;
        if (s.degree == 1) {
          s.accel = accel;
          s.degree = 2;
        } else {
          s.accel += (accel - s.accel) * alpha;
        }
        s.vel += (s.accel * dt) * alpha;
      }
    }
    s.pos = pos;
  }
  uint32_t degree_;
  uint32_t bits_ = 0;
  std::array<State, kMaxPointerId + 1> state_{};
};

class Legacy : public Accumulating {
 public:
  Legacy() : Accumulating(200 * 1000000LL, false) {}
  std::optional<float> velocity(int32_t pointer_id) const override {
    auto it = movements_.find(pointer_id);
    if (it == movements_.end() || it->second.empty()) return std::nullopt;
    const auto& mv = it->second;
    size_t size = mv.size();
    const nsecs_t kMinDuration = 10 * 1000000LL;
    nsecs_t min_time = mv[size - 1].event_time - horizon_;
    size_t oldest = size - 1;
    for (size_t i = size; i-- > 0;) {
      if (mv[i].event_time < min_time) break;
      oldest = i;
    }
    float accum = 0;
    uint32_t used = 0;
    nsecs_t last_duration = 0;
    for (size_t i = oldest; i < size; i++) {
      nsecs_t duration = mv[i].event_time - mv[oldest].event_time;
      if (duration >= kMinDuration) {
        float scale = 1000000000.0f / float(duration);
        float v = (mv[i].position - mv[oldest].position) * scale;
        accum = (accum * float(last_duration) + v * float(duration)) / float(duration + last_duration);
        last_duration = duration;
        used += 1;
      }
    }
    if (used) return accum;
    return std::nullopt;
  }
};

float kinetic_energy_to_velocity(float work) {
  constexpr float kSqrt2 = 1.41421356237f;
  return float(work < 0 ? -1.0 : 1.0) * sqrtf(fabsf(work)) * kSqrt2;
}

class Impulse : public Accumulating {
 public:
  explicit Impulse(bool delta_values) : Accumulating(100 * 1000000LL, true), delta_values_(delta_values) {}
  std::optional<float> velocity(int32_t pointer_id) const override {
    auto it = movements_.find(pointer_id);
    if (it == movements_.end() || it->second.empty()) return std::nullopt;
    const auto& mv = it->second;
    float work = 0;
    for (size_t i = 0; i + 1 < mv.size(); i++) {
      float vprev = kinetic_energy_to_velocity(work);
      float delta = delta_values_ ? mv[i + 1].position : mv[i + 1].position - mv[i].position;
      float vcurr = delta / (kSecondsPerNano * float(mv[i + 1].event_time - mv[i].event_time));
      work += (vcurr - vprev) * fabsf(vcurr);
      if (i == 0) work *= 0.5f;  // the initial condition
    }
    return kinetic_energy_to_velocity(work);
  }

 private:
  bool delta_values_;
};

std::unique_ptr<StrategyBase> create_strategy(int32_t strategy, bool delta_values) {
  switch (strategy) {
    case kImpulse: return std::make_unique<Impulse>(delta_values);
    case kLsq1: return std::make_unique<LeastSquares>(1);
    case kLsq3: return std::make_unique<LeastSquares>(3);
    case kWlsq2Delta: return std::make_unique<LeastSquares>(2, LeastSquares::Weighting::kDelta);
    case kWlsq2Central: return std::make_unique<LeastSquares>(2, LeastSquares::Weighting::kCentral);
    case kWlsq2Recent: return std::make_unique<LeastSquares>(2, LeastSquares::Weighting::kRecent);
    case kInt1: return std::make_unique<Integrating>(1);
    case kInt2: return std::make_unique<Integrating>(2);
    case kLegacy: return std::make_unique<Legacy>();
    case kLsq2:
    default: return std::make_unique<LeastSquares>(2);
  }
}

// VelocityTracker, and the JNI's VelocityTrackerState around it.
class Tracker {
 public:
  explicit Tracker(int32_t strategy) : override_(strategy) {}

  void clear() {
    bits_ = 0;
    active_.reset();
    strategies_.clear();
  }

  void add_movement(const MotionEvent& e) {
    std::set<int32_t> axes;
    switch (e.action_masked()) {
      case kActionDown:
      case kActionHoverEnter:
        clear();
        axes = {kAxisXv, kAxisYv};
        break;
      case kActionPointerDown:
        clear_pointer(e.pointer_id(size_t(e.action_index())));
        axes = {kAxisXv, kAxisYv};
        break;
      case kActionMove:
      case kActionHoverMove:
        axes = {kAxisXv, kAxisYv};
        break;
      case kActionPointerUp:
        if (e.flags() & kFlagCanceled) {
          clear_pointer(e.pointer_id(size_t(e.action_index())));
          return;
        }
        [[fallthrough]];
      case kActionUp:
        if (e.event_time() - last_event_time_ > kAssumePointerStoppedTime) {
          strategies_.erase(kAxisXv);
          strategies_.erase(kAxisYv);
        }
        return;
      case kActionScroll:
        axes = {kAxisScroll};
        break;
      case kActionCancel:
        clear();
        return;
      default:
        return;
    }
    for (size_t h = 0; h <= e.history_size(); h++) {
      nsecs_t t = e.historical_event_time(h);
      for (size_t i = 0; i < e.pointer_count(); i++) {
        if (e.is_resampled(i, h)) continue;
        int32_t id = e.pointer_id(i);
        for (int32_t axis : axes) add_movement(t, id, axis, e.historical_axis_value(axis, i, h));
      }
    }
  }

  void compute(int32_t units, float max_velocity) {
    computed_.clear();
    for (const auto& [axis, strategy] : strategies_) {
      for (int32_t id = 0; id <= kMaxPointerId; id++) {
        if (!(bits_ & (1u << id))) continue;
        std::optional<float> v = strategy->velocity(id);
        if (v) computed_[{axis, id}] = std::clamp(*v * float(units) / 1000, -max_velocity, max_velocity);
      }
    }
  }

  float velocity(int32_t axis, int32_t id) const {
    if (id == -1) {  // ACTIVE_POINTER_ID
      if (!active_) return 0;
      id = *active_;
    }
    auto it = computed_.find({axis, id});
    return it == computed_.end() ? 0 : it->second;
  }

 private:
  void clear_pointer(int32_t id) {
    bits_ &= ~(1u << id);
    if (active_ && *active_ == id) {
      active_.reset();
      if (bits_) active_ = int32_t(std::countr_zero(bits_));
    }
    for (auto& [_, s] : strategies_) s->clear_pointer(id);
  }

  void add_movement(nsecs_t t, int32_t id, int32_t axis, float position) {
    if (id < 0 || id > kMaxPointerId) return;  // LOG(FATAL) in libinput
    if ((bits_ & (1u << id)) && t - last_event_time_ > kAssumePointerStoppedTime) strategies_.clear();
    last_event_time_ = t;
    bits_ |= 1u << id;
    if (!active_) active_ = id;
    auto it = strategies_.find(axis);
    if (it == strategies_.end()) {
      bool differential = axis == kAxisScroll;
      int32_t chosen = (differential || override_ == kDefault) ? (axis == kAxisScroll ? kImpulse : kLsq2) : override_;
      it = strategies_.emplace(axis, create_strategy(chosen, differential)).first;
    }
    it->second->add_movement(t, id, position);
  }

  int32_t override_;
  nsecs_t last_event_time_ = 0;
  uint32_t bits_ = 0;
  std::optional<int32_t> active_;
  std::map<int32_t, std::unique_ptr<StrategyBase>> strategies_;
  std::map<std::pair<int32_t, int32_t>, float> computed_;
};

struct TrackerBox {
  std::mutex lock;
  Tracker tracker;
  explicit TrackerBox(int32_t strategy) : tracker(strategy) {}
};

// Kind tag: unique across the runtime (tests/check_handle_kinds.cmake).
HandleTable<TrackerBox>& trackers() {
  static auto* t = new HandleTable<TrackerBox>(0x1133);  // never destroyed
  return *t;
}

std::shared_ptr<TrackerBox> tracker(Runtime& rt, int64_t h) {
  auto t = trackers().get(h);
  if (!t) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] VelocityTracker invalide");
  return t;
}

}  // namespace

void register_framework_velocity_tracker(rt::NativeRegistry& r) {
  const char* vt = "Landroid/view/VelocityTracker;";
  r.bind(vt, "nativeInitialize", "(I)J", [](Runtime&, NativeArgs& a) -> uint64_t {
    int32_t strategy = a.i32(0);
    if (strategy < kImpulse || strategy > kLegacy) strategy = kDefault;  // getStrategyFromInt
    return rt::ret_long(trackers().add(std::make_shared<TrackerBox>(strategy)));
  });
  r.bind(vt, "nativeDispose", "(J)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    trackers().remove(a.i64(0));
    return 0;
  });
  r.bind(vt, "nativeClear", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto t = tracker(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(t->lock);
    t->tracker.clear();
    return 0;
  });
  r.bind(vt, "nativeAddMovement", "(JLandroid/view/MotionEvent;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto t = tracker(rt, a.i64(0));
    if (a.h(2) == kNull) rt.throw_npe({});
    rt::Object& o = rt.nonnull(a.h(2), "MotionEvent");
    rt::Field* f = find_field(o.klass, "mNativePtr", "J");
    if (!f) rt.throw_new("Ljava/lang/InternalError;", "MotionEvent sans mNativePtr");
    int64_t ptr = int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32));
    auto event = motion_event_of(ptr);
    if (!event) {
      log::warn("VelocityTracker", "nativeAddMovement failed because MotionEvent was finalized.");
      return 0;
    }
    std::lock_guard<std::mutex> guard(t->lock);
    t->tracker.add_movement(*event);
    return 0;
  });
  r.bind(vt, "nativeComputeCurrentVelocity", "(JIF)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto t = tracker(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(t->lock);
    t->tracker.compute(a.i32(2), a.f32(3));
    return 0;
  });
  r.bind(vt, "nativeGetVelocity", "(JII)F", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto t = tracker(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(t->lock);
    return rt::ret_float(t->tracker.velocity(a.i32(2), a.i32(3)));
  });
  r.bind(vt, "nativeIsAxisSupported", "(I)Z", [](Runtime&, NativeArgs& a) -> uint64_t {
    int32_t axis = a.i32(0);
    return rt::ret_bool(axis == kAxisXv || axis == kAxisYv || axis == kAxisScroll);
  });
}

}  // namespace aa::bridge
