#pragma once

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "framework-bridge/bridge.h"

namespace aa::backend {

// The fingers on the PC's touchscreen as those of Android's (TouchInputMapper): each one keeps the lowest id that was
// free when it came down, and every change is a MotionEvent with all of them, by ascending id. The ids of the host are
// any numbers (Windows's pointer ids).
class Fingers {
 public:
  struct Event {
    int32_t action = 0;  // MotionEvent's, with the index of the finger for ACTION_POINTER_DOWN and ACTION_POINTER_UP
    std::vector<bridge::TouchPointer> fingers;
  };
  // Nothing for a finger already down, or one more than Android's MAX_POINTERS.
  std::optional<Event> down(uint32_t host_id, float x, float y);
  // Nothing for an unknown finger or one that did not move.
  std::optional<Event> move(uint32_t host_id, float x, float y);
  std::optional<Event> up(uint32_t host_id, float x, float y);
  // The gesture is over for all of them, whose next messages are ignored.
  std::optional<Event> cancel();
  bool any() const { return !held_.empty(); }
  bool holds(uint32_t host_id) { return find(host_id) != held_.end(); }

 private:
  struct Held {
    uint32_t host_id = 0;
    bridge::TouchPointer finger;
  };
  std::vector<Held>::iterator find(uint32_t host_id);
  Event event(int32_t action) const;
  std::vector<Held> held_;  // by ascending id of Android's
};

// How much a zoom asked with Ctrl and the wheel (the pinch of a touchpad comes the same way) spreads two fingers.
float pinch_scale(float notches);

}  // namespace aa::backend
