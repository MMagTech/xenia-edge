/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_NUI_NUI_FRAME_STEADY_H_
#define XENIA_KERNEL_NUI_NUI_FRAME_STEADY_H_

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "xenia/base/memory.h"

namespace xe {
namespace kernel {
namespace nui {

// Takes the throws out of the hands in a skeleton frame, for a system screen
// that is about to look for them there. The title's own tracking has a hand
// somewhere else for a moment, dozens of times a minute when the player sits.
// The dashboard's hand routine (dashnui.xex 0x9E781CC8) has a rule against
// that, but it can't work there: the dashboard runs the routine for every
// picture it draws, so with the same body twice, and the rule needs the body
// before and the one after next to each other.
//
// Ours, a console has nothing like it: a hand that is off its way is put back
// where it was for one body, with its wrist and elbow. If the next body has it
// off its way too, it did move. While an arm is really moving nothing is put
// back, as the dashboard tells a wave by how many bodies in a row are quick,
// and nothing is ever smoothed. The joints' states stay what they were.
class FrameSteady {
 public:
  static constexpr int kSkeletonCount = 6;

  // Once for every new body. Time is in seconds, from any start. Returns how
  // many hands were put back.
  int Steady(uint8_t* frame, double time) {
    int put_back = 0;
    for (int i = 0; i < kSkeletonCount; ++i) {
      uint8_t* skeleton = frame + kSkeletonsOffset + i * kSkeletonSize;
      Player& player = players_[i];
      const uint32_t id = xe::load_and_swap<uint32_t>(skeleton + 4);
      if (xe::load_and_swap<uint32_t>(skeleton) != kTracked) {
        player = {};
        continue;
      }
      if (id != player.tracking_id) {
        player = {};
        player.tracking_id = id;
      }
      put_back += SteadyArm(skeleton, kElbowLeft, player.arms[0], time);
      put_back += SteadyArm(skeleton, kElbowRight, player.arms[1], time);
    }
    return put_back;
  }

 private:
  // The frame as titles have it: a header, then six skeletons.
  static constexpr uint32_t kSkeletonsOffset = 0x30;
  static constexpr uint32_t kSkeletonSize = 0x1C0;
  static constexpr uint32_t kJointsOffset = 0x20;
  static constexpr uint32_t kJointStatesOffset = 0x160;
  static constexpr uint32_t kTracked = 2;
  // The wrist and the hand come after it.
  static constexpr uint32_t kElbowLeft = 5;
  static constexpr uint32_t kElbowRight = 9;
  static constexpr int kArmJoints = 3;
  static constexpr int kHand = 2;

  // Tried on recorded players: how far off its way a hand may be to be believed
  // at once.
  static constexpr float kBelieveDistance = 0.05f;
  // An arm really moves when a hand goes on the same way in two bodies in a row
  // at this speed: a throw goes out and back, or out and stays. It is the speed
  // of the console's slower wave (dashnui.xex 0x9E786438 to 0x9E786D08). A
  // recorded wave had 12 cm from one body to the next.
  static constexpr float kMovingSpeed = 0.7f;
  // And still does for this long, over the turns of a wave.
  static constexpr float kMovingSeconds = 0.5f;
  // How far along its way, for bodies that come unevenly.
  static constexpr float kWayAhead = 1.5f;
  // Bodies are 1/30 s apart, but may be handed over in a bunch.
  static constexpr float kMinSeconds = 1.0f / 60.0f;
  // After this many seconds without a body nothing is known.
  static constexpr float kForgetSeconds = 0.2f;

  struct Vector {
    float x, y, z;
  };
  struct Arm {
    bool is_known = false;
    // As last believed, and the hand's pace there in meters a second.
    Vector joints[kArmJoints] = {};
    Vector pace = {};
    double time = 0.0;
    // Where the hand was in the body since, if that was put back.
    bool is_doubted = false;
    Vector doubted = {};
    double doubted_time = 0.0;
    // Where the hand was in the last body, put back or not, its pace to there,
    // and when it last moved for real.
    Vector seen = {};
    Vector seen_pace = {};
    double seen_time = 0.0;
    double moving_time = -1.0;
  };
  struct Player {
    uint32_t tracking_id = 0;
    Arm arms[2];
  };

  static Vector Minus(const Vector& a, const Vector& b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
  }
  static float Dot(const Vector& a, const Vector& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
  }
  static float Length(const Vector& a) { return std::sqrt(Dot(a, a)); }

  // How far a hand is from anywhere between where it was and where its pace
  // would have it.
  static float OffTheWay(const Vector& hand, const Vector& from,
                         const Vector& pace, float seconds) {
    const Vector moved = Minus(hand, from);
    const float ahead = seconds * kWayAhead;
    const Vector way = {pace.x * ahead, pace.y * ahead, pace.z * ahead};
    const float length_squared = Dot(way, way);
    const float t =
        length_squared > 0.0f
            ? std::clamp(Dot(moved, way) / length_squared, 0.0f, 1.0f)
            : 0.0f;
    return Length(Minus(moved, {way.x * t, way.y * t, way.z * t}));
  }

  static Vector Pace(const Vector& to, const Vector& from, float seconds) {
    const Vector moved = Minus(to, from);
    return {moved.x / seconds, moved.y / seconds, moved.z / seconds};
  }

  static void NoteMove(const Vector& hand, Arm& arm, double time) {
    const Vector pace = Pace(
        hand, arm.seen, std::max(float(time - arm.seen_time), kMinSeconds));
    const float speed = Length(pace), last_speed = Length(arm.seen_pace);
    // The same way: to within 60 degrees.
    if (speed > kMovingSpeed && last_speed > kMovingSpeed &&
        Dot(pace, arm.seen_pace) > 0.5f * speed * last_speed) {
      arm.moving_time = time;
    }
    arm.seen = hand;
    arm.seen_pace = pace;
    arm.seen_time = time;
  }

  // True if the arm was put back.
  static bool SteadyArm(uint8_t* skeleton, uint32_t elbow, Arm& arm,
                        double time) {
    if (!xe::load_and_swap<uint32_t>(skeleton + kJointStatesOffset +
                                     (elbow + kHand) * 4)) {
      arm = {};
      return false;
    }
    uint8_t* positions = skeleton + kJointsOffset + elbow * 0x10;
    Vector joints[kArmJoints];
    for (int i = 0; i < kArmJoints; ++i) {
      const uint8_t* position = positions + i * 0x10;
      joints[i] = {xe::load_and_swap<float>(position),
                   xe::load_and_swap<float>(position + 4),
                   xe::load_and_swap<float>(position + 8)};
    }
    const Vector& hand = joints[kHand];
    if (time - arm.time > kForgetSeconds || time < arm.time) {
      arm = {};
    }
    Vector pace = {};
    if (arm.is_known) {
      NoteMove(hand, arm, time);
      Vector from = arm.joints[kHand];
      float seconds = std::max(float(time - arm.time), kMinSeconds);
      if (time - arm.moving_time > kMovingSeconds &&
          OffTheWay(hand, from, arm.pace, seconds) > kBelieveDistance) {
        if (!arm.is_doubted) {
          arm.is_doubted = true;
          arm.doubted = hand;
          arm.doubted_time = time;
          for (int i = 0; i < kArmJoints; ++i) {
            uint8_t* position = positions + i * 0x10;
            xe::store_and_swap<float>(position, arm.joints[i].x);
            xe::store_and_swap<float>(position + 4, arm.joints[i].y);
            xe::store_and_swap<float>(position + 8, arm.joints[i].z);
          }
          return true;
        }
        // Not where it was in two bodies: it did move, and on from the first.
        from = arm.doubted;
        seconds = std::max(float(time - arm.doubted_time), kMinSeconds);
      }
      pace = Pace(hand, from, seconds);
    } else {
      arm.seen = hand;
      arm.seen_time = time;
    }
    arm.is_known = true;
    arm.is_doubted = false;
    std::copy(joints, joints + kArmJoints, arm.joints);
    arm.pace = pace;
    arm.time = time;
    return false;
  }

  Player players_[kSkeletonCount];
};

}  // namespace nui
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_NUI_NUI_FRAME_STEADY_H_
