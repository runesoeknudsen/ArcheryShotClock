#pragma once

#include <cstdint>

#include "trace.h"

// Keeps the wireless controls alive on a power source that cannot drive the
// panel at full power.
//
// The field failure this guards against: at high brightness the panel draws
// more than a modest power bank can deliver, the rail sags, and the board
// brown-out restarts into the same bright panel - a restart loop in which the
// access point never stays up long enough for the web controls to be used,
// and the brightness can then never be turned down.
//
// The guard breaks the loop with a brightness cap. Because a restart wipes
// memory, the only state that survives one is a small counter of consecutive
// power-fault boots, which the caller keeps in flash. The cap is derived from
// that counter on every boot: two faults in a row halve the configured
// brightness, every further fault halves again down to the floor. A clean
// boot resets the counter, so a supply that has proven itself returns the
// panel to full brightness without tools or settings work.
//
// The policy is core logic, testable without hardware; the caller owns the
// platform specifics - reading the reset reason, persisting the counter,
// applying the cap to the display driver.

namespace Core {

// Consecutive power-fault boots before the cap engages. One fault can be a
// one-off; a repeat while the panel was bright again is the loop itself.
constexpr uint8_t POWER_GUARD_TRIP_COUNT = 2;

// The cap halves per further fault once tripped, down to the caller's floor.
constexpr uint8_t POWER_GUARD_HALVE_SHIFT = 1;

// Restart reasons that mean the supply failed under load. On the device these
// come from the boot ROM; the core only decides what to do about them. The
// caller maps its platform's reset reasons onto these.
enum class PowerFault : uint8_t {
  // Clean boot: power-on, deliberate software restart, wake from deep sleep.
  None = 0,
  // The rail collapsed while the board was drawing load.
  Brownout = 1,
  // A crash or watchdog - counted as a power fault because a starving rail is
  // one of the ways a running board dies unexpectedly.
  Crash = 2,
};

class PowerGuard {
public:
  explicit PowerGuard(Tracer& tracer) : tracer_(tracer) {}

  // Feed one boot. streak carries the counter the caller persisted across
  // restarts; it is updated in place and must be saved by the caller. The
  // returned cap never exceeds configured and never falls below floor, and
  // the caller applies it before anything draws.
  uint8_t boot(uint8_t& streak, PowerFault fault, uint8_t configured, uint8_t floor, uint32_t nowMs);

private:
  Tracer& tracer_;
};

}  // namespace Core
