#include "sound.h"

namespace Core {

SoundController::SoundController(SoundOutput& output)
    : output_(output),
      tracer_(nullptr),
      beepMs_(DEFAULT_BEEP_MS),
      gapMs_(DEFAULT_GAP_MS),
      stepStartedAt_(0),
      lastNowMs_(0),
      totalBeeps_(0),
      remainingBeeps_(0),
      enabled_(true),
      playing_(false),
      active_(false) {}

SoundController::SoundController(SoundOutput& output, Tracer& tracer)
    : output_(output),
      tracer_(&tracer),
      beepMs_(DEFAULT_BEEP_MS),
      gapMs_(DEFAULT_GAP_MS),
      stepStartedAt_(0),
      lastNowMs_(0),
      totalBeeps_(0),
      remainingBeeps_(0),
      enabled_(true),
      playing_(false),
      active_(false) {}

void SoundController::setEnabled(bool enabled) {
  enabled_ = enabled;
  if (!enabled_) stop();
}

void SoundController::setPattern(uint16_t beepMs, uint16_t gapMs) {
  if (beepMs > 0) beepMs_ = beepMs;
  if (gapMs > 0) gapMs_ = gapMs;
  // The pattern is part of the serial record: a reader must be able to check
  // the on/off boundaries against it without guessing. Announced whenever it
  // changes so a capture made after a change is still self-describing.
  if (tracer_ != nullptr) tracer_->soundPattern(beepMs_, gapMs_);
}

void SoundController::playSignal(SignalCode code, uint32_t now) { play(signalCount(code), now); }

void SoundController::play(uint8_t beeps, uint32_t now) {
  if (!enabled_ || beeps == 0) return;
  totalBeeps_ = beeps;
  remainingBeeps_ = beeps;
  playing_ = true;
  lastNowMs_ = now;
  beginBeep(now);
}

void SoundController::beginBeep(uint32_t now) {
  stepStartedAt_ = now;
  active_ = true;
  output_.setActive(true);
  if (tracer_ != nullptr) tracer_->sound(now, true, remainingBeeps_, totalBeeps_, beepMs_);
}

void SoundController::update(uint32_t now) {
  lastNowMs_ = now;
  if (!playing_) return;

  while (playing_) {
    const uint16_t stepMs = active_ ? beepMs_ : gapMs_;
    if (now - stepStartedAt_ < stepMs) return;
    stepStartedAt_ += stepMs;

    if (active_) {
      // The beep just finished. Fall silent, and stop altogether if that was
      // the last one - a trailing gap would delay the next signal for nothing.
      active_ = false;
      output_.setActive(false);
      // The falling edge reports what is left once this beep has ended, so a
      // reader can count down: two beeps read left 2 on, then left 1 off.
      if (tracer_ != nullptr) tracer_->sound(now, false, static_cast<uint8_t>(remainingBeeps_ - 1), totalBeeps_, 0);
      remainingBeeps_--;
      if (remainingBeeps_ == 0) {
        playing_ = false;
        return;
      }
    } else {
      beginBeep(stepStartedAt_);
    }
  }
}

void SoundController::stop() {
  const bool wasActive = active_;
  playing_ = false;
  active_ = false;
  remainingBeeps_ = 0;
  output_.setActive(false);
  if (tracer_ != nullptr && wasActive) tracer_->sound(lastNowMs_, false, 0, totalBeeps_, 0);
}

}  // namespace Core
