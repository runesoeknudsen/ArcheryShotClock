#include <WiFi.h>
#include <esp_heap_caps.h>
#include <esp_system.h>

#include "config.h"
#include "core/match_logic.h"
#include "core/power_guard.h"
#include "core/shot_clock.h"
#include "core/snapshot.h"
#include "core/sound.h"
#include "core/trace.h"
#include "display.h"
#include "hal/buttons.h"
#include "hal/log_buffer.h"
#include "hal/serial_trace.h"
#include "settings.h"
#include "speaker_output.h"
#include "sound_outputs.h"
#include "web_ui.h"

Settings settings;
SettingsStore settingsStore;
Display display;

SerialTraceSink serialTrace;
LogBufferSink logBuffer;
// The UART and the web UI must show the same log, not two separately generated
// ones, or the two accounts could disagree about what happened.
TeeSink traceSink(serialTrace, logBuffer);
Core::Tracer tracer(traceSink);
// Caps the panel brightness when restarts look like a power loop, so the
// wireless controls stay reachable on a supply that cannot drive the panel.
Core::PowerGuard powerGuard(tracer);
uint8_t effectiveBrightness = Config::DEFAULT_BRIGHTNESS;

Core::ShotClock shotClock(tracer);
Core::MatchLogic match(tracer);
ActiveBuzzerOutput buzzer;
SpeakerOutput speaker;
CombinedSoundOutput soundOutput(buzzer, speaker);
Core::SoundController sound(soundOutput, tracer);
WebUi webUi(settings, settingsStore, shotClock, match, sound, speaker, tracer, logBuffer);
ButtonPanel buttons;
EmergencyStop emergencyStop;

namespace {
Core::StateSnapshot lastSnapshot;
Core::StateSnapshot lastPanelSnapshot;
Settings lastPanelSettings{};
uint32_t lastHeartbeat = 0;
uint32_t lastFrameChecksum = 0;
bool haveFrame = false;
bool havePanelRender = false;

uint32_t displayedSeconds(uint32_t remainingMs) {
  return remainingMs / 1000U + (remainingMs % 1000U != 0 ? 1U : 0U);
}

bool isClockContent(Core::DisplayContent content) {
  return content == Core::DisplayContent::Clock || content == Core::DisplayContent::ClockAndEnd;
}

bool panelShowsClock(const Core::StateSnapshot& state) {
  if (settings.lineCount == 0 || isClockContent(state.display)) return true;
  for (uint8_t index = 1; index < settings.lineCount; index++) {
    if (isClockContent(static_cast<Core::DisplayContent>(settings.lines[index]))) return true;
  }
  return false;
}

bool samePanelSnapshot(const Core::StateSnapshot& previous, const Core::StateSnapshot& current,
                       bool compareClock) {
  return previous.phase == current.phase && previous.light == current.light &&
         previous.display == current.display &&
         (!compareClock || displayedSeconds(previous.remainingMs) == displayedSeconds(current.remainingMs)) &&
         previous.endNumber == current.endNumber && previous.arrowsShot == current.arrowsShot &&
         previous.arrowsPerEnd == current.arrowsPerEnd && previous.score[0] == current.score[0] &&
         previous.score[1] == current.score[1] && previous.setPoints[0] == current.setPoints[0] &&
         previous.setPoints[1] == current.setPoints[1] && previous.shooter == current.shooter &&
         previous.detail == current.detail && previous.details == current.details &&
         previous.waves == current.waves;
}

bool samePanelSettings(const Settings& previous, const Settings& current) {
  if (previous.brightness != current.brightness || previous.clockSeconds != current.clockSeconds ||
      previous.showAbcd != current.showAbcd || previous.abcdVertical != current.abcdVertical ||
      previous.showEndLabels != current.showEndLabels || previous.abcdFollowTimer != current.abcdFollowTimer ||
      previous.abcdColour != current.abcdColour || previous.panelPreset != current.panelPreset ||
      previous.orientation != current.orientation || previous.lineCount != current.lineCount ||
      previous.lineScale != current.lineScale || previous.heroLine != current.heroLine) {
    return false;
  }
  for (uint8_t index = 0; index < current.lineCount; index++) {
    if (previous.lines[index] != current.lines[index]) return false;
  }
  return true;
}

const char* changeCause(const Core::StateSnapshot& previous, const Core::StateSnapshot& current) {
  if (previous.phase != current.phase) return Core::name(current.phase);
  if (previous.arrowsShot != current.arrowsShot) return "arrows";
  if (previous.remainingMs != current.remainingMs) return "tick";
  return "change";
}

void drawPanel(uint32_t now, const Core::StateSnapshot& state) {
  const bool compareClock = panelShowsClock(state);
  if (havePanelRender && samePanelSnapshot(lastPanelSnapshot, state, compareClock) &&
      samePanelSettings(lastPanelSettings, settings)) {
    return;
  }

  DisplayLogic::RenderRequest style;
  style.clockSeconds = settings.clockSeconds;
  style.showAbcd = settings.showAbcd;
  style.abcdVertical = settings.abcdVertical;
  style.showEndLabels = settings.showEndLabels;
  style.abcdFollowTimer = settings.abcdFollowTimer;
  style.abcdColour = settings.abcdColour;
  DisplayLogic::applyLayout(style, static_cast<DisplayLogic::PanelPreset>(settings.panelPreset),
                            static_cast<DisplayLogic::Orientation>(settings.orientation), settings.lines,
                            settings.lineCount, static_cast<DisplayLogic::LineScaleMode>(settings.lineScale),
                            settings.heroLine);
  const DisplayLogic::RenderResult result = display.render(state, effectiveBrightness, style);
  lastPanelSnapshot = state;
  lastPanelSettings = settings;
  havePanelRender = true;
  if (haveFrame && result.checksum == lastFrameChecksum) return;
  lastFrameChecksum = result.checksum;
  haveFrame = true;
  webUi.setPanelText(result.text);
  tracer.render(now, Core::name(state.display), Core::name(state.light), result.text, result.checksum,
                result.litPixels);
}

// The suspend button toggles, because suspending and resuming are the same
// decision seen from either side and a second button for it would be one more
// thing to reach for under pressure.
void applyButton(uint32_t now, ButtonControl control, bool longPress) {
  tracer.input(now, "btn", name(control), longPress ? 1 : 0);
  switch (control) {
    case ButtonControl::Start: shotClock.start(now); break;
    case ButtonControl::Stop: shotClock.stop(now); break;
    case ButtonControl::LineClear: shotClock.lineClear(now); break;
    case ButtonControl::NextEnd:
      // Closing the end is one decision: the clock moves on and, if the match
      // module is running, the end is scored.
      if (match.isEnabled()) match.completeEnd(now);
      shotClock.nextEnd(now);
      break;
    case ButtonControl::Suspend:
      if (shotClock.snapshot().phase == Core::Phase::Suspended) {
        shotClock.resume(now);
      } else {
        shotClock.suspend(now);
      }
      break;
    case ButtonControl::Count: break;
  }
}

void publishState(uint32_t now) {
  const Core::StateSnapshot& snapshot = shotClock.snapshot();
  if (!snapshot.sameAs(lastSnapshot)) {
    tracer.state(now, snapshot, changeCause(lastSnapshot, snapshot));
    lastSnapshot = snapshot;
    lastHeartbeat = now;
    return;
  }

  if (now - lastHeartbeat >= Config::TRACE_HEARTBEAT_MS) {
    tracer.heartbeat(now, snapshot);
    // Fragmentation is what takes the access point down, and it is invisible
    // without a number, so the heap travels with the heartbeat.
    tracer.health(now, ESP.getFreeHeap(), ESP.getMinFreeHeap(),
                  heap_caps_get_largest_free_block(MALLOC_CAP_8BIT), WiFi.softAPgetStationNum());
    lastHeartbeat = now;
  }
}
}  // namespace

void setup() {
  display.begin();

  Serial.begin(Config::SERIAL_BAUD);
  tracer.boot(millis(), Config::FIRMWARE_ID);

  settings = settingsStore.load();
  tracer.setLevel(static_cast<Core::TraceLevel>(settings.traceLevel));
  const uint8_t persistedStreak = settings.powerFaultStreak;

  // The panel must never draw at the configured brightness while a power loop
  // is suspected: the cap is resolved before the first frame, because a boot
  // that draws bright again is the loop's next turn.
  Core::PowerFault fault = Core::PowerFault::None;
  switch (esp_reset_reason()) {
    case ESP_RST_BROWNOUT: fault = Core::PowerFault::Brownout; break;
    case ESP_RST_PANIC:
    case ESP_RST_TASK_WDT:
    case ESP_RST_INT_WDT:
    case ESP_RST_WDT: fault = Core::PowerFault::Crash; break;
    default: break;
  }
  effectiveBrightness = powerGuard.boot(settings.powerFaultStreak, fault, settings.brightness,
                                         Config::POWER_GUARD_FLOOR_BRIGHTNESS, millis());
  // Only the changed counter is worth flash wear; the cap is recomputed from
  // it on every boot anyway.
  if (settings.powerFaultStreak != persistedStreak) settingsStore.save(settings);

  sound.setPattern(settings.beepMs, settings.gapMs);
  shotClock.configure(millis(), sessionConfigFrom(settings));
  match.configure(millis(), matchConfigFrom(settings));
  match.enable(millis(), settings.matchLogic);
  shotClock.setDisplayContent(millis(), static_cast<Core::DisplayContent>(settings.displayContent));
  tracer.config(millis(), "brightness", 0, settings.brightness);
  tracer.config(millis(), "brightness_cap", 0, effectiveBrightness);
  tracer.config(millis(), "volume", 0, settings.volume);
  tracer.config(millis(), "beep_ms", 0, settings.beepMs);
  tracer.config(millis(), "gap_ms", 0, settings.gapMs);

  buzzer.begin();
  speaker.setVolume(settings.volume);
  speaker.begin();
  display.configure(DisplayLogic::geometryFor(static_cast<DisplayLogic::PanelPreset>(settings.panelPreset),
                                             static_cast<DisplayLogic::Orientation>(settings.orientation)));
  buttons.begin();
  // Armed before Wi-Fi comes up, so the emergency stop works from the first
  // moment the board is running rather than from the moment the AP is ready.
  emergencyStop.begin();

  lastSnapshot = shotClock.snapshot();
  tracer.state(millis(), lastSnapshot, "boot");
  drawPanel(millis(), lastSnapshot);

  WiFi.mode(WIFI_AP);
  WiFi.softAP(Config::AP_NAME, Config::AP_PASSWORD);
  tracer.configText(millis(), "ap_ip", "", WiFi.softAPIP().toString().c_str());
  webUi.begin();
  webUi.setBrightnessCap(effectiveBrightness < settings.brightness ? effectiveBrightness : 0);

  lastHeartbeat = millis();
}

void loop() {
  const uint32_t now = millis();

  // The emergency stop is served before anything else in the loop, and its
  // timestamp comes from the interrupt rather than from here.
  uint32_t emergencyAt = 0;
  if (emergencyStop.taken(emergencyAt)) {
    tracer.input(emergencyAt, "btn", "emergency", 0);
    shotClock.emergency(emergencyAt);
  }

  ButtonControl control = ButtonControl::Start;
  bool longPress = false;
  while (buttons.poll(now, control, longPress)) applyButton(now, control, longPress);

  webUi.handleClient(now);
  shotClock.update(now);

  // The clock queues signals rather than playing them, so the sound layer and
  // the trace consume the same sequence in the same order. A project signal
  // that is not an Article 11.3 beep count - the two-minute break warning -
  // comes through the tone request instead, which is a one-shot latch.
  Core::SignalCode signal = Core::SignalCode::None;
  while (shotClock.takeSignal(signal)) sound.playSignal(signal, now);
  if (shotClock.takeBreakWarning()) sound.playTone(Core::BREAK_WARNING_TONE_MS, now);

  sound.update(now);
  speaker.update(now);

  shotClock.setMatchTotals(match.state().runningTotal, match.state().setPoints);
  publishState(now);
  drawPanel(now, shotClock.snapshot());

  const uint32_t droppedRecords = serialTrace.takeDropped();
  if (droppedRecords > 0) tracer.dropped(now, droppedRecords);
  serialTrace.drain();
}
