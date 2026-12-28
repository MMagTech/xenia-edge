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
#include <cstdint>
#include <iterator>
#include <utility>

namespace xe {
namespace kernel {
namespace nui {

// The place a player points at, in meters across and up from a point just below
// and outside the pointing arm's shoulder, cleaned up by the rules of a
// console's own hand cursor. The dashboard has a routine for it (dashnui.xex
// 0x9E781CC8), and the same one is in games. Each rule counts bodies, none of
// them time:
// - Shoulders and head are held still while the body moves less than 5 cm.
// - Each hand goes through a weighted sum of its last 10 positions.
// - Then it moves by a share of its step only, the shorter the step the
//   smaller, and smaller still for a hand that is mostly guessed.
// - A hand that isn't seen stays where it was.
// Ours: the zone the hand moves in, which hand points, and a glide from body to
// body, as our screens are drawn more often than bodies come.
class HandCursor {
 public:
  struct Position {
    float x, y;
  };
  struct Joint {
    float x, y, z;
    uint32_t state;  // 0 not tracked, 1 inferred, 2 tracked.
  };
  struct Body {
    Joint head, shoulder_center, shoulder_left, shoulder_right;
    Joint hand_left, hand_right;
  };

  // How far a hand reaches, with the cursor in the middle: no position is
  // farther out than half of it.
  static constexpr float kReachX = 0.5f;
  static constexpr float kReachY = 0.4f;

  void Reset() { *this = HandCursor(); }

  // The bodies from now on are another player's. The cursor travels to their
  // hand from where it is.
  void NewPlayer() {
    const HandCursor old = *this;
    *this = HandCursor();
    has_position_ = old.has_position_;
    target_ = old.target_;
    glide_from_ = old.glide_from_;
    glide_velocity_ = old.glide_velocity_;
    glide_start_ = old.glide_start_;
    travel_ = old.travel_;
    travel_start_ = old.travel_start_;
  }

  // Once for every new body. Times are in seconds, from any start. False if the
  // hand isn't tracked in this one.
  bool AddBody(const Body& body, double time) {
    HoldShoulders(body);
    FilterHand(0, body.hand_left);
    FilterHand(1, body.hand_right);
    const int hand_before = hand_;
    const int hand = ChooseHand(body);
    if (hand < 0 || !hands_[hand].has_position) {
      return false;
    }
    const Joint& joint = hands_[hand].position;
    // No farther than the reach, or the cursor would take its time to come back
    // from outside.
    // From the pointing arm's own shoulder and a bit outward, as on the console
    // (its zone is turned outward by 15 degrees, 0x9E77EC28), so that no place
    // on the screen needs the hand before the chest: tracking is worst there.
    const Joint& own = hand ? shoulder_right_ : shoulder_left_;
    const float center_x =
        own.state ? own.x + (hand ? kCenterOutward : -kCenterOutward)
                  : shoulder_center_.x;
    const Position position = {
        std::clamp(joint.x - center_x, kReachX * -0.5f, kReachX * 0.5f),
        std::clamp(joint.y - (shoulder_center_.y - kCenterBelowShoulders),
                   kReachY * -0.5f, kReachY * 0.5f)};
    if (!has_hand_ || hand != hand_before) {
      StartAt(position, time);
    } else {
      const Spring shown = Glide(time);
      glide_from_ = shown.position;
      glide_velocity_ = shown.velocity;
      glide_start_ = time;
      target_ = position;
    }
    return (hand ? body.hand_right : body.hand_left).state != 0;
  }

  // Whether there has been a hand to show since the start.
  bool has_position() const { return has_position_; }

  // Where the cursor is at a time, for each picture drawn.
  Position At(double time) const {
    Position shown = Glide(time).position;
    const float t = float((time - travel_start_) / kTravelSeconds);
    if (t < 1.0f) {
      // Off slowly and in slowly.
      const float left = 1.0f - t * t * (3.0f - 2.0f * t);
      shown.x += travel_.x * left;
      shown.y += travel_.y * left;
    }
    return shown;
  }

 private:
  static constexpr float kCenterBelowShoulders = 0.15f;
  // Ours, for the console's 15 degrees: the middle of the zone is this far
  // outside the shoulder.
  static constexpr float kCenterOutward = 0.12f;

  // The console's rule, from 0x9E783580 on: the held shoulders and head stay
  // where they are until the one that moved least has moved by this much.
  static constexpr float kHoldDistance = 0.05f;
  // Then they follow by a share that is the meters beyond it, up to this.
  static constexpr float kHoldShareMax = 0.1f;

  // The console's sum of the last 10 positions of a hand, the newest first
  // (0x9E785E58, its table at 0x9E825240). Across and toward the sensor it
  // hardly smooths, up and down it does.
  static constexpr int kSumPositions = 10;
  static constexpr float kSumAcross[kSumPositions] = {
      0.858586f, 0.282828f, -0.020202f, -0.121212f, -0.090909f,
      0.0f,      0.080808f, 0.080808f,  -0.070707f, 0.0f};
  static constexpr float kSumUp[kSumPositions] = {
      0.313287f,  0.301632f,  0.248019f,  0.168765f,  0.080186f,
      -0.001399f, -0.059674f, -0.078322f, -0.041026f, 0.068531f};

  // The console's rule (0x9E783904, 0x9E782A88): a step of the hand counts in
  // full from this many meters on for each meter the head is farther than half
  // a meter from the sensor, and a shorter one for as much less as it is
  // shorter.
  static constexpr float kRadiusPerMeter = 0.5f / 3.5f;
  static constexpr float kHeadNear = 0.5f;
  // And from four times as far on for a hand that was tracked in one or none of
  // the last three bodies, until it was in all three (0x9E783900).
  static constexpr float kGuessedRadius = 4.0f;
  // Ours, for a head that isn't tracked: as for one at 1.2 m.
  static constexpr float kRadiusMin = 0.1f;

  // Ours: the time the cursor takes after a new body, so that it doesn't go in
  // steps on a screen that is drawn more often than bodies come.
  static constexpr float kGlideSeconds = 0.016f;
  // Ours, a guess: the cursor's way from one hand to the other.
  static constexpr float kTravelSeconds = 0.2f;

  // Ours: a hand has to be this much farther forward than the other to take
  // over, and for this many bodies, as tracking swaps them for one or two.
  static constexpr float kForwardDistance = 0.1f;
  static constexpr int kForwardBodies = 5;

  struct Hand {
    Joint last[kSumPositions] = {};  // The newest first.
    int count = 0;
    uint32_t states_seen = 0;  // Of the last three bodies, a bit each.
    bool is_guessed = false;
    bool has_position = false;
    Joint position = {};  // Filtered.
  };

  static float Distance(const Joint& a, const Joint& b) {
    return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z);
  }

  void HoldShoulders(const Body& body) {
    // The center goes along with the three that the console holds.
    Joint* const held[] = {&head_, &shoulder_left_, &shoulder_right_,
                           &shoulder_center_};
    const Joint* const seen[] = {&body.head, &body.shoulder_left,
                                 &body.shoulder_right, &body.shoulder_center};
    float moved = -1.0f;
    for (int i = 0; i < 4; ++i) {
      if (!seen[i]->state) {
        continue;
      }
      if (!held[i]->state) {
        *held[i] = *seen[i];
      }
      const float distance = Distance(*held[i], *seen[i]);
      if (held[i] != &shoulder_center_) {
        moved = moved < 0.0f ? distance : std::min(moved, distance);
      }
    }
    const float share = std::clamp(moved - kHoldDistance, 0.0f, kHoldShareMax);
    for (int i = 0; i < 4; ++i) {
      if (seen[i]->state) {
        held[i]->x += share * (seen[i]->x - held[i]->x);
        held[i]->y += share * (seen[i]->y - held[i]->y);
        held[i]->z += share * (seen[i]->z - held[i]->z);
      }
    }
  }

  void FilterHand(int index, const Joint& joint) {
    Hand& hand = hands_[index];
    // Guessed from two of the last three bodies on, and no longer when it was
    // tracked in all three. So it is in the first two, as on the console.
    hand.states_seen =
        ((hand.states_seen << 1) | (joint.state == 2 ? 1 : 0)) & 0b111;
    const int seen = int(hand.states_seen & 1) +
                     int((hand.states_seen >> 1) & 1) +
                     int((hand.states_seen >> 2) & 1);
    if (seen >= 3) {
      hand.is_guessed = false;
    } else if (seen <= 1) {
      hand.is_guessed = true;
    }
    // The sum of the last 10. With fewer it is the newest.
    std::copy_backward(hand.last, hand.last + kSumPositions - 1,
                       hand.last + kSumPositions);
    hand.last[0] = joint;
    hand.count = std::min(hand.count + 1, kSumPositions);
    Joint summed = joint;
    if (hand.count == kSumPositions) {
      summed.x = summed.y = summed.z = 0.0f;
      for (int i = 0; i < kSumPositions; ++i) {
        summed.x += kSumAcross[i] * hand.last[i].x;
        summed.y += kSumUp[i] * hand.last[i].y;
        summed.z += kSumAcross[i] * hand.last[i].z;
      }
    }
    if (!hand.has_position) {
      if (joint.state) {
        hand.position = summed;
        hand.has_position = true;
      }
      return;
    }
    if (!joint.state) {
      return;
    }
    const float radius =
        std::max((head_.z - kHeadNear) * kRadiusPerMeter, kRadiusMin) *
        (hand.is_guessed ? kGuessedRadius : 1.0f);
    const float share =
        std::min(Distance(summed, hand.position) / radius, 1.0f);
    hand.position.x += share * (summed.x - hand.position.x);
    hand.position.y += share * (summed.y - hand.position.y);
    hand.position.z += share * (summed.z - hand.position.z);
  }

  // The hand to follow, 0 left or 1 right. Under 0 if neither is tracked, at
  // the start.
  int ChooseHand(const Body& body) {
    const Joint& left = body.hand_left;
    const Joint& right = body.hand_right;
    if (hand_ < 0) {
      if (!left.state && !right.state) {
        return -1;
      }
      // The one held out farther toward the sensor points.
      hand_ = !left.state || (right.state && right.z <= left.z) ? 1 : 0;
      forward_bodies_ = 0;
    }
    const Joint* hand = hand_ ? &right : &left;
    const Joint* other = hand_ ? &left : &right;
    const bool other_is_forward =
        other->state && (!hand->state || other->z < hand->z - kForwardDistance);
    forward_bodies_ = other_is_forward ? forward_bodies_ + 1 : 0;
    if (forward_bodies_ >= kForwardBodies) {
      hand_ = 1 - hand_;
      forward_bodies_ = 0;
    }
    return hand_;
  }

  void StartAt(const Position& position, double time) {
    if (has_position_) {
      const Position shown = At(time);
      travel_ = {shown.x - position.x, shown.y - position.y};
      travel_start_ = time;
    }
    has_position_ = has_hand_ = true;
    target_ = glide_from_ = position;
    glide_velocity_ = {};
    glide_start_ = time;
  }

  // On the way from glide_from_ to target_ as on a critically damped spring, so
  // that it never steps or overshoots.
  struct Spring {
    Position position, velocity;
  };
  Spring Glide(double time) const {
    const float turns =
        std::clamp(float((time - glide_start_) / kGlideSeconds), 0.0f, 60.0f);
    const float decay = std::exp(-turns);
    const auto glide = [&](float from, float velocity, float target,
                           float& position_now, float& velocity_now) {
      const float away = from - target;
      const float change = velocity * kGlideSeconds + away;
      position_now = target + (away + change * turns) * decay;
      velocity_now = (velocity - change * turns / kGlideSeconds) * decay;
    };
    Spring now;
    glide(glide_from_.x, glide_velocity_.x, target_.x, now.position.x,
          now.velocity.x);
    glide(glide_from_.y, glide_velocity_.y, target_.y, now.position.y,
          now.velocity.y);
    return now;
  }

  // Held still.
  Joint head_ = {}, shoulder_center_ = {};
  Joint shoulder_left_ = {}, shoulder_right_ = {};

  Hand hands_[2];
  int hand_ = -1;  // 0 left, 1 right.
  int forward_bodies_ = 0;

  // Whether target_ is this player's hand.
  bool has_hand_ = false;
  bool has_position_ = false;
  // The hand, filtered.
  Position target_ = {};
  Position glide_from_ = {};
  Position glide_velocity_ = {};
  double glide_start_ = 0.0;  // When the last body came.
  // What is left at travel_start_ of the way from where another hand was.
  Position travel_ = {};
  double travel_start_ = -1e9;
};

}  // namespace nui
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_NUI_NUI_HAND_CURSOR_H_
