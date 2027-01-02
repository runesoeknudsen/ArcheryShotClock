#include "power_guard.h"

namespace Core {

uint8_t PowerGuard::boot(uint8_t& streak, PowerFault fault, uint8_t configured, uint8_t floor, uint32_t nowMs) {
  if (fault == PowerFault::None) {
    // The panel ran until something clean stopped it, so the power source has
    // proved itself: forget the fault streak and let the director's
    // brightness stand.
    streak = 0;
    return configured;
  }

  streak = static_cast<uint8_t>(streak + 1);
  if (streak < POWER_GUARD_TRIP_COUNT) {
    // One fault is not a pattern. Boot at full brightness once more: if the
    // supply holds, the next clean boot clears the streak, and if it does
    // not, this boot is the second fault that trips the cap.
    return configured;
  }

  // Repeated faults: halve once for reaching the trip count, then again for
  // every fault after it, down to the floor. Never above what the director
  // configured, never below the floor that keeps the panel legible.
  uint8_t steps = static_cast<uint8_t>(streak - POWER_GUARD_TRIP_COUNT + 1);
  uint32_t reduced = configured;
  while (steps-- > 0) reduced >>= POWER_GUARD_HALVE_SHIFT;
  uint8_t cap = static_cast<uint8_t>(reduced);
  if (cap < floor) cap = floor;
  if (cap > configured) cap = configured;

  const TraceField fields[] = {
      {"brightness", configured},
      {"cap", cap},
      {"faults", streak},
  };
  tracer_.rule(nowMs, "session", "power_guard", fields, 3, "repeated power faults");
  return cap;
}

}  // namespace Core
