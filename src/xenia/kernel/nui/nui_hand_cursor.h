/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_NUI_NUI_HAND_CURSOR_H_
#define XENIA_KERNEL_NUI_NUI_HAND_CURSOR_H_

#include <algorithm>
#include <cmath>

namespace xe {
namespace kernel {
namespace nui {

// Turns the positions of a tracked hand, which shake and come 20 to 30 times a
// second, into a cursor that glides over pictures drawn more often than that.
// Positions are in meters.
class HandCursor {
 public:
  struct Position {
    float x, y;
  };

  void Reset() { has_position_ = false; }

  // A new tracked position, seconds after the one before. guessed: the title's
  // tracker didn't see the hand and guessed where it is.
  //
  // The filter is the 1 Euro one (Casiez, Roussel, Vogel, CHI 2012): the slower
  // the hand, the harder it is held, so that a still hand hardly shakes and a
  // moving one isn't left behind.
  void AddPosition(Position position, float seconds, bool guessed) {
    if (!has_position_) {
      has_position_ = true;
      target_ = shown_ = position;
      hand_velocity_ = shown_velocity_ = {0.0f, 0.0f};
      return;
    }
    seconds = std::clamp(seconds, 0.005f, 0.2f);
    const float velocity_weight = Weight(kVelocityCutoff, seconds);
    hand_velocity_.x += velocity_weight *
                        ((position.x - target_.x) / seconds - hand_velocity_.x);
    hand_velocity_.y += velocity_weight *
                        ((position.y - target_.y) / seconds - hand_velocity_.y);
    const float speed = std::hypot(hand_velocity_.x, hand_velocity_.y);
    const float weight =
        Weight(kStillCutoff + kCutoffPerSpeed * speed, seconds) *
        (guessed ? kGuessedWeight : 1.0f);
    target_.x += weight * (position.x - target_.x);
    target_.y += weight * (position.y - target_.y);
  }

  // Where the cursor is, seconds after it was last asked for: on its way to the
  // hand as on a critically damped spring, so it never steps or overshoots.
  Position Advance(float seconds) {
    seconds = std::clamp(seconds, 0.0f, 0.2f);
    const float decay = std::exp(-seconds / kGlideSeconds);
    Glide(shown_.x, shown_velocity_.x, target_.x, seconds, decay);
    Glide(shown_.y, shown_velocity_.y, target_.y, seconds, decay);
    return shown_;
  }

 private:
  // Chosen by running six minutes of logged hands of people in front of a
  // sensor through it. The cursor is about 0.1 s behind a moving hand. Held
  // still it shakes less than a third as much as following each position by a
  // fixed share did, which was half as far behind. With a shorter glide it goes
  // in steps from position to position. A higher cutoff per speed gains little
  // time for the shake it brings back.
  static constexpr float kStillCutoff = 0.8f;     // Hz
  static constexpr float kCutoffPerSpeed = 5.0f;  // Hz per m/s
  static constexpr float kVelocityCutoff = 1.0f;  // Hz
  static constexpr float kGuessedWeight = 0.5f;
  static constexpr float kGlideSeconds = 0.02f;

  // Of a new value in a low-pass filter.
  static float Weight(float cutoff, float seconds) {
    const float turns = 2.0f * 3.14159265f * cutoff * seconds;
    return turns / (turns + 1.0f);
  }
  static void Glide(float& value, float& velocity, float target, float seconds,
                    float decay) {
    const float away = value - target;
    const float change = (velocity + away / kGlideSeconds) * seconds;
    velocity = (velocity - change / kGlideSeconds) * decay;
    value = target + (away + change) * decay;
  }

  bool has_position_ = false;
  // The hand, filtered.
  Position target_ = {0.0f, 0.0f};
  Position hand_velocity_ = {0.0f, 0.0f};
  Position shown_ = {0.0f, 0.0f};
  Position shown_velocity_ = {0.0f, 0.0f};
};

}  // namespace nui
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_NUI_NUI_HAND_CURSOR_H_
