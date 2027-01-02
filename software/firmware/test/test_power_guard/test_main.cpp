#include <unity.h>

#include <string>

#include "core/power_guard.h"

namespace {
class Sink : public Core::TraceSink {
public:
  void write(const char* line, uint16_t length) override { lines.append(line, length); }
  std::string lines;
};
Sink sink;
Core::Tracer tracer{sink};

// Each call gets a fresh guard; the policy carries no memory of its own -
// only the caller-held streak does.
Core::PowerGuard guard() { return Core::PowerGuard(tracer); }
}  // namespace

// A clean boot is the power source proving itself: the streak clears and the
// director's brightness stands, however rough the past was.
void test_a_clean_boot_restores_the_configured_brightness() {
  uint8_t streak = 5;
  TEST_ASSERT_EQUAL_UINT8(255, guard().boot(streak, Core::PowerFault::None, 255, 8, 1000));
  TEST_ASSERT_EQUAL_UINT8(0, streak);
}

// One brownout can be a one-off, so the cap waits for a repeat.
void test_one_fault_alone_does_not_limit() {
  uint8_t streak = 0;
  TEST_ASSERT_EQUAL_UINT8(255, guard().boot(streak, Core::PowerFault::Brownout, 255, 8, 1000));
  TEST_ASSERT_EQUAL_UINT8(1, streak);
}

// The second fault in a row is the loop itself: the cap halves the brightness.
void test_a_repeated_fault_halves_the_brightness() {
  uint8_t streak = 1;
  TEST_ASSERT_EQUAL_UINT8(127, guard().boot(streak, Core::PowerFault::Brownout, 255, 8, 2000));
  TEST_ASSERT_EQUAL_UINT8(2, streak);
}

// Every fault past the trip count halves again, down to the floor, so a
// supply that only manages a fraction of the panel still converges.
void test_the_ladder_walks_down_to_the_floor() {
  uint8_t streak = 2;
  TEST_ASSERT_EQUAL_UINT8(63, guard().boot(streak, Core::PowerFault::Brownout, 255, 8, 3000));
  TEST_ASSERT_EQUAL_UINT8(31, guard().boot(streak, Core::PowerFault::Brownout, 255, 8, 4000));
  TEST_ASSERT_EQUAL_UINT8(15, guard().boot(streak, Core::PowerFault::Brownout, 255, 8, 5000));
  TEST_ASSERT_EQUAL_UINT8(8, guard().boot(streak, Core::PowerFault::Brownout, 255, 8, 6000));
  TEST_ASSERT_EQUAL_UINT8(8, guard().boot(streak, Core::PowerFault::Brownout, 255, 8, 7000));
  TEST_ASSERT_EQUAL_UINT8(7, streak);
}

// The cap never exceeds what the director configured: one fault leaves a low
// setting untouched, and the floor never raises a tiny setting.
void test_a_low_configuration_stays_untouched() {
  uint8_t streak = 0;
  TEST_ASSERT_EQUAL_UINT8(64, guard().boot(streak, Core::PowerFault::Crash, 64, 8, 1000));
  streak = 9;
  TEST_ASSERT_EQUAL_UINT8(3, guard().boot(streak, Core::PowerFault::Brownout, 3, 8, 2000));
}

// The failure this guard exists for: bright panel, restart, bright panel,
// restart - each boot at the configured brightness until the streak trips.
void test_a_power_loop_is_broken_by_the_second_restart() {
  uint8_t streak = 0;
  TEST_ASSERT_EQUAL_UINT8(255, guard().boot(streak, Core::PowerFault::Brownout, 255, 8, 1000));
  // The caller would have flashed the streak of 1 before the brownout struck
  // again, so the next boot sees 1 and trips.
  TEST_ASSERT_EQUAL_UINT8(127, guard().boot(streak, Core::PowerFault::Brownout, 255, 8, 2000));
  // And once running, the next clean boot clears the streak: the supply that
  // holds at the reduced cap is trusted again.
  TEST_ASSERT_EQUAL_UINT8(255, guard().boot(streak, Core::PowerFault::None, 255, 8, 60000));
}

// The trip is recorded, so a serial capture shows why the panel went dim.
void test_the_trip_is_recorded_with_its_inputs() {
  sink.lines.clear();
  uint8_t streak = 1;
  guard().boot(streak, Core::PowerFault::Brownout, 255, 8, 2000);
  TEST_ASSERT_TRUE(sink.lines.find("\"what\":\"power_guard\"") != std::string::npos);
  TEST_ASSERT_TRUE(sink.lines.find("\"cap\":127") != std::string::npos);
  TEST_ASSERT_TRUE(sink.lines.find("\"faults\":2") != std::string::npos);
}

void setUp() {
  tracer.setLevel(Core::TraceLevel::Normal);
}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_a_clean_boot_restores_the_configured_brightness);
  RUN_TEST(test_one_fault_alone_does_not_limit);
  RUN_TEST(test_a_repeated_fault_halves_the_brightness);
  RUN_TEST(test_the_ladder_walks_down_to_the_floor);
  RUN_TEST(test_a_low_configuration_stays_untouched);
  RUN_TEST(test_a_power_loop_is_broken_by_the_second_restart);
  RUN_TEST(test_the_trip_is_recorded_with_its_inputs);
  return UNITY_END();
}
