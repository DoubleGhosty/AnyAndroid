#include "input/fingers.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace aa::backend {

namespace {

constexpr int32_t kDown = 0, kUp = 1, kMove = 2, kCancel = 3, kPointerDown = 5, kPointerUp = 6;  // MotionEvent.ACTION_*
constexpr size_t kMaxFingers = 16;                                                               // MAX_POINTERS

int32_t with_index(int32_t action, size_t index) { return action | int32_t(index << 8); }

}  // namespace

std::vector<Fingers::Held>::iterator Fingers::find(uint32_t host_id) {
  return std::find_if(held_.begin(), held_.end(), [host_id](const Held& h) { return h.host_id == host_id; });
}

Fingers::Event Fingers::event(int32_t action) const {
  Event e;
  e.action = action;
  for (const Held& h : held_) e.fingers.push_back(h.finger);
  return e;
}

std::optional<Fingers::Event> Fingers::down(uint32_t host_id, float x, float y) {
  if (held_.size() >= kMaxFingers || find(host_id) != held_.end()) return std::nullopt;
  size_t index = 0;  // the ids are 0, 1, 2... up to the first free one
  while (index < held_.size() && held_[index].finger.id == int32_t(index)) index++;
  Held h;
  h.host_id = host_id;
  h.finger = {int32_t(index), x, y};
  held_.insert(held_.begin() + std::ptrdiff_t(index), h);
  return event(held_.size() == 1 ? kDown : with_index(kPointerDown, index));
}

std::optional<Fingers::Event> Fingers::move(uint32_t host_id, float x, float y) {
  auto h = find(host_id);
  if (h == held_.end() || (h->finger.x == x && h->finger.y == y)) return std::nullopt;
  h->finger.x = x;
  h->finger.y = y;
  return event(kMove);
}

std::optional<Fingers::Event> Fingers::up(uint32_t host_id, float x, float y) {
  auto h = find(host_id);
  if (h == held_.end()) return std::nullopt;
  h->finger.x = x;
  h->finger.y = y;
  const size_t index = size_t(h - held_.begin());
  Event e = event(held_.size() == 1 ? kUp : with_index(kPointerUp, index));
  held_.erase(h);
  return e;
}

std::optional<Fingers::Event> Fingers::cancel() {
  if (held_.empty()) return std::nullopt;
  Event e = event(kCancel);
  held_.clear();
  return e;
}

float pinch_scale(float notches) { return std::pow(1.25f, std::clamp(notches, -4.0f, 4.0f)); }

}  // namespace aa::backend
