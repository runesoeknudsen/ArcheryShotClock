#include <unity.h>

#include <cstdlib>
#include <string>
#include <vector>

#include "core/shot_clock.h"
#include "core/sound.h"

// These tests read the firmware the way a serial capture does: as NDJSON
// records. Everything an official or logcheck.py could verify from the UART -
// the flow, the beep counts, the on/off boundaries and their timing - is
// asserted here against the same records the device writes.

namespace {

class RecordingSink : public Core::TraceSink {
public:
  void write(const char* line, uint16_t length) override { lines.emplace_back(line, length); }

  std::vector<std::string> lines;
};

// A tiny reader for the fields these tests care about. The trace is machine
// format, but the tests only need one integer or string at a time.
long readNumber(const std::string& line, const char* key, long fallback = -1) {
  const std::string needle = std::string("\"") + key + "\":";
  const size_t at = line.find(needle);
  if (at == std::string::npos) return fallback;
  return std::strtol(line.c_str() + at + needle.size(), nullptr, 10);
}

std::string readText(const std::string& line, const char* key) {
  const std::string needle = std::string("\"") + key + "\":\"";
  const size_t at = line.find(needle);
  if (at == std::string::npos) return "";
  const size_t start = at + needle.size();
  const size_t end = line.find('"', start);
  return end == std::string::npos ? "" : line.substr(start, end - start);
}

struct Record {
  std::string kind;
  long t;
  std::string code;
  long beeps;
  long beepMs;
  long gapMs;
  bool on;
  long left;
  long of;
};

Record parse(const std::string& line) {
  Record record;
  record.kind = readText(line, "r");
  record.t = readNumber(line, "t");
  record.code = readText(line, "code");
  record.beeps = readNumber(line, "beeps");
  record.beepMs = readNumber(line, "beep_ms");
  record.gapMs = readNumber(line, "gap_ms");
  record.on = line.find("\"on\":true") != std::string::npos;
  record.left = readNumber(line, "left");
  record.of = readNumber(line, "of");
  return record;
}

std::vector<Record> recordsOf(const std::vector<std::string>& lines) {
  std::vector<Record> records;
  for (const std::string& line : lines) records.push_back(parse(line));
  return records;
}

class FakeSoundOutput : public Core::SoundOutput {
public:
  void setActive(bool active) override { active_ = active; }
  bool active() const { return active_; }

private:
  bool active_ = false;
};

struct Harness {
  RecordingSink sink;
  Core::Tracer tracer{sink};
  Core::ShotClock clock{tracer};
  FakeSoundOutput output;
  Core::SoundController sound{output, tracer};
  uint32_t now = 1000;

  Harness() { tracer.setLevel(Core::TraceLevel::Minimal); }

  void configure(const Core::SessionConfig& config) {
    clock.configure(now, config);
    sound.setPattern(250, 200);
  }

  // Advances in ten millisecond steps, the way the main loop polls, so every
  // edge lands on a step boundary exactly as it does on the device.
  void advance(uint32_t ms) {
    for (uint32_t step = 0; step < ms; step += 10) {
      now += 10;
      clock.update(now);
      drain();
      sound.update(now);
    }
  }

  void drain() {
    Core::SignalCode signal = Core::SignalCode::None;
    while (clock.takeSignal(signal)) sound.playSignal(signal, now);
  }

  std::vector<Record> records() const { return recordsOf(sink.lines); }

  std::vector<Record> ofKind(const char* kind) const {
    std::vector<Record> found;
    for (const Record& record : records()) {
      if (record.kind == kind) found.push_back(record);
    }
    return found;
  }

  std::vector<uint32_t> risingEdges() const {
    std::vector<uint32_t> rising;
    for (const Record& edge : ofKind("SOUND")) {
      if (edge.on) rising.push_back(static_cast<uint32_t>(edge.t));
    }
    return rising;
  }
};

Core::SessionConfig baseConfig() {
  Core::SessionConfig config;
  config.mode = Core::Mode::IndividualNonAlternating;
  config.eventClass = Rules::EventClass::Announced;
  config.arrowsPerEnd = 3;
  config.abcdRotation = false;
  return config;
}

}  // namespace

// A start must sound occupy then start, two beeps then one, with every edge
// inside the announced pattern and nothing between the edges.
void test_the_serial_log_shows_the_occupy_and_start_patterns_with_their_timing() {
  Harness harness;
  harness.configure(baseConfig());

  harness.clock.start(harness.now);
  harness.drain();
  harness.advance(10300);

  const std::vector<Record> signals = harness.ofKind("SIGNAL");
  TEST_ASSERT_EQUAL_UINT32(2, signals.size());
  TEST_ASSERT_EQUAL_STRING("OCCUPY_LINE", signals[0].code.c_str());
  TEST_ASSERT_EQUAL_INT(2, signals[0].beeps);
  TEST_ASSERT_EQUAL_STRING("START", signals[1].code.c_str());
  TEST_ASSERT_EQUAL_INT(1, signals[1].beeps);
  // Every SIGNAL carries the announced pattern so a capture is checkable.
  for (const Record& signal : signals) {
    TEST_ASSERT_EQUAL_INT(250, signal.beepMs);
    TEST_ASSERT_EQUAL_INT(200, signal.gapMs);
  }

  // 2 + 1 beeps, each with a rising and a falling edge.
  const std::vector<Record> sounds = harness.ofKind("SOUND");
  TEST_ASSERT_EQUAL_UINT32(6, sounds.size());

  const std::vector<uint32_t> rising = harness.risingEdges();
  TEST_ASSERT_EQUAL_UINT32(3, rising.size());
  // Beeps of one signal sit one beep plus one gap apart. Edges land on ten
  // millisecond loop steps, so the tolerance is one step either way.
  TEST_ASSERT_INT_WITHIN(20, 450, static_cast<int>(rising[1] - rising[0]));
  // The start beep belongs to the next signal, ten seconds later.
  TEST_ASSERT_INT_WITHIN(20, 9550, static_cast<int>(rising[2] - rising[1]));
}

// The countdown of a two-beep signal must read left 2, left 1: an official
// replaying the log must be able to count the signal from it.
void test_sound_edges_count_down_so_a_capture_can_replay_the_signal() {
  Harness harness;
  harness.configure(baseConfig());

  harness.clock.start(harness.now);
  harness.drain();
  harness.advance(20);

  std::vector<Record> sounds = harness.ofKind("SOUND");
  TEST_ASSERT_EQUAL_UINT32(1, sounds.size());
  TEST_ASSERT_TRUE(sounds[0].on);
  TEST_ASSERT_EQUAL_INT(2, sounds[0].left);
  TEST_ASSERT_EQUAL_INT(2, sounds[0].of);
  TEST_ASSERT_EQUAL_INT(250, sounds[0].beepMs);

  harness.advance(300);
  sounds = harness.ofKind("SOUND");
  TEST_ASSERT_EQUAL_UINT32(2, sounds.size());
  TEST_ASSERT_FALSE(sounds[1].on);
  TEST_ASSERT_EQUAL_INT(1, sounds[1].left);
  TEST_ASSERT_EQUAL_INT(2, sounds[1].of);
  // The beep lasted its announced length, within one loop step.
  TEST_ASSERT_INT_WITHIN(20, 250, static_cast<int>(sounds[1].t - sounds[0].t));
}

// The counts on the wire must always match Article 11.3, exactly what
// logcheck.py checks in a captured log.
void test_signal_counts_stay_within_the_article_11_3_vocabulary() {
  Harness harness;
  harness.configure(baseConfig());

  harness.clock.start(harness.now);
  harness.advance(10010);
  harness.clock.stop(harness.now);
  harness.clock.lineClear(harness.now);
  harness.advance(20);

  const long expected[] = {2, 1, 2, 3};
  const char* codes[] = {"OCCUPY_LINE", "START", "STOP", "SCORING"};
  const std::vector<Record> signals = harness.ofKind("SIGNAL");
  TEST_ASSERT_EQUAL_UINT32(4, signals.size());
  for (uint8_t index = 0; index < 4; index++) {
    TEST_ASSERT_EQUAL_STRING(codes[index], signals[index].code.c_str());
    TEST_ASSERT_EQUAL_INT(expected[index], signals[index].beeps);
  }
}

// The panel clock steps one second at a time, evenly. A skipped or doubled
// step is visible to the eye on the field, so the boundaries between
// displayed seconds must stay one second apart within a loop step.
void test_displayed_seconds_step_evenly_so_the_panel_never_jitters() {
  Harness harness;
  harness.configure(baseConfig());

  harness.clock.start(harness.now);
  harness.advance(11000);

  const uint32_t periodMs = harness.clock.snapshot().periodMs;
  uint32_t last = harness.clock.snapshot().remainingMs / 1000U + (harness.clock.snapshot().remainingMs % 1000U ? 1U : 0U);
  uint32_t lastChange = harness.now;
  std::vector<uint32_t> deltas;
  for (uint32_t step = 0; step < periodMs && step < 12000; step += 10) {
    harness.now += 10;
    harness.clock.update(harness.now);
    const uint32_t remaining = harness.clock.snapshot().remainingMs;
    const uint32_t shown = remaining / 1000U + (remaining % 1000U ? 1U : 0U);
    if (shown != last) {
      deltas.push_back(harness.now - lastChange);
      lastChange = harness.now;
      last = shown;
    }
  }

  // Half a minute would need thirty steps; twelve seconds give at least ten.
  TEST_ASSERT_GREATER_OR_EQUAL_UINT32(10, deltas.size());
  for (const uint32_t delta : deltas) TEST_ASSERT_INT_WITHIN(20, 1000, static_cast<int>(delta));
}

// Issue #22: with automatic scoring the capture shows one three-beep scoring
// signal at the end finish, no two-beep stop before it, and the record says
// the transition was automatic.
void test_the_serial_log_shows_the_automatic_scoring_signal() {
  Core::SessionConfig config = baseConfig();
  config.autoScoring = true;
  Harness harness;
  harness.configure(config);

  harness.clock.start(harness.now);
  harness.advance(100010);
  harness.advance(1000);

  TEST_ASSERT_EQUAL(Core::Phase::Scoring, harness.clock.snapshot().phase);

  const std::vector<Record> signals = harness.ofKind("SIGNAL");
  TEST_ASSERT_EQUAL_UINT32(3, signals.size());
  TEST_ASSERT_EQUAL_STRING("OCCUPY_LINE", signals[0].code.c_str());
  TEST_ASSERT_EQUAL_STRING("START", signals[1].code.c_str());
  TEST_ASSERT_EQUAL_STRING("SCORING", signals[2].code.c_str());
  TEST_ASSERT_EQUAL_INT(3, signals[2].beeps);

  bool automatic = false;
  for (const std::string& line : harness.sink.lines) {
    if (line.find("\"what\":\"scoring\"") != std::string::npos &&
        line.find("\"reason\":\"automatic\"") != std::string::npos) {
      automatic = true;
    }
  }
  TEST_ASSERT_TRUE(automatic);

  // Three rising edges for the scoring signal, spaced by beep plus gap, and
  // none of them is a stop signal: the queue never held one.
  const std::vector<uint32_t> rising = harness.risingEdges();
  TEST_ASSERT_EQUAL_UINT32(6, rising.size());
  TEST_ASSERT_INT_WITHIN(20, 450, static_cast<int>(rising[4] - rising[3]));
  TEST_ASSERT_INT_WITHIN(20, 450, static_cast<int>(rising[5] - rising[4]));
}

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_the_serial_log_shows_the_occupy_and_start_patterns_with_their_timing);
  RUN_TEST(test_sound_edges_count_down_so_a_capture_can_replay_the_signal);
  RUN_TEST(test_signal_counts_stay_within_the_article_11_3_vocabulary);
  RUN_TEST(test_displayed_seconds_step_evenly_so_the_panel_never_jitters);
  RUN_TEST(test_the_serial_log_shows_the_automatic_scoring_signal);
  return UNITY_END();
}
