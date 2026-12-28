/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// Started by dcwestra (https://github.com/dcwestra/xenia-edge); later work
// by MMagTech.

#ifndef XENIA_KERNEL_NUI_NUI_HUD_H_
#define XENIA_KERNEL_NUI_NUI_HUD_H_

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <mutex>

#include "xenia/kernel/nui/nui_hand_cursor.h"

namespace xe {
namespace kernel {
namespace nui {

// What the system's Kinect UI sees of the players: the skeleton frames a
// Kinect title's NUI runtime hands xam every frame (message 0x2B002), from
// which a hand cursor drives Kinect dialogs as on a console.
class NuiHud {
 public:
  static constexpr int kSkeletonCount = 6;
  static constexpr int kJointCount = 20;

  ~NuiHud();

  struct Vec3 {
    float x, y, z;
  };

  // What the Kinect Guide gesture did on a frame (xam 17559 0x8180A0B0).
  struct GuideGestureResult {
    // The longest hold so far, 0 to 1 of the time it takes.
    float progress = 0.0f;
    // A player held it long enough: who.
    bool seen = false;
    uint32_t tracking_id = 0;
    // The frame's number, counted from the title's first one.
    uint32_t frame = 0;
  };

  // The message's skeletons, as the title sent them (big-endian). With
  // detect_guide_gesture, also looks for the Kinect Guide gesture in them;
  // seated: the title asked for seated tracking (its init flag 0x200).
  GuideGestureResult OnSkeletonFrame(const uint8_t* message, uint32_t size,
                                     bool detect_guide_gesture = false,
                                     bool seated = false);

  // Marks every player's hands and wrists in a skeleton frame as not seen.
  static void HideHands(uint8_t* frame);

  // Message 0x2B001 (xam 0x816AC460, 0x81809708): no Guide gesture counts
  // for that long, and holds so far start again.
  void HoldBackGuideGesture(uint32_t ms);

  // Where the hand of the player with the tracking ID (any tracked player for
  // 0 or an ID not in view) points, 0 to 1 across and down. False with no
  // tracked player, or none recently.
  bool GetHandCursor(uint32_t tracking_id, float& x_out, float& y_out);
  // Whose hand GetHandCursor followed last, 0 for nobody yet.
  uint32_t cursor_tracking_id();

  // Where the title's identity runtime has the player with the tracking ID, as
  // it wrote in the last frame: one of its slots, or a NuiIdentity answer. As
  // xam 17559 keeps it for its sign-in (0x8180EC70). False if they aren't in
  // that frame.
  bool GetEnrollmentIndex(uint32_t tracking_id, uint32_t& index_out);
  // The same for the user number it has them as, 0xFE for nobody's.
  bool GetUserIndex(uint32_t tracking_id, uint32_t& user_index_out);
  // How many frames the title has handed over.
  uint32_t frame_count();

 private:
  struct Joint {
    float x, y, z;
    uint32_t state;  // 0 not tracked, 1 inferred, 2 tracked.
  };
  struct Skeleton {
    uint32_t state;  // 2 tracked.
    uint32_t tracking_id;
    uint32_t enrollment_index;
    uint32_t user_index;
    uint32_t quality_flags;
    Joint joints[kJointCount];
  };

  // Per skeleton slot, as xam keeps it (0x2C0 bytes a slot from +0x10 of
  // its gesture object).
  struct GuideSlot {
    float hold_ms = 0.0f;   // +0x1B0
    float rearm_ms = 0.0f;  // +0x1B4, the wait before a hold counts
    bool held = false;      // +0x1B8, the pose was held last frame
    Vec3 forward = {};      // +0x10, the way the body faces, smoothed
    Vec3 side = {};         // +0x20, the body's right
    Vec3 hand_left = {};    // +0x170 to +0x1A0, smoothed
    Vec3 shoulder_left = {};
    Vec3 hand_right = {};
    Vec3 shoulder_right = {};
    bool half_logged = false;  // ours: the half-way log line of this hold
  };
  // xam 0x818098E0: both shoulders seen and the body turned to the sensor.
  // Keeps the slot's facing and side directions.
  bool GuideFacing(GuideSlot& slot, const Skeleton& skeleton, const Vec3& up);
  // xam 0x81809AF0: the left arm held straight out and down to the side,
  // the right arm down, the body upright.
  bool GuidePose(GuideSlot& slot, const Skeleton& skeleton, const Vec3& up,
                 bool seated);
  GuideGestureResult DetectGuideGesture(float dt_ms, const Vec3& up,
                                        bool seated);

  // Appends the tracked skeletons to kinect_skeleton_log, if it's set.
  void LogSkeletons();

  // The tracked player with the ID, or the first one for 0. Null if there is
  // none. With the mutex held.
  const Skeleton* FindPlayer(uint32_t tracking_id) const;
  // Takes the cursor to its player's hand in the last frame. With the mutex
  // held.
  void MoveCursor();

  std::mutex mutex_;
  Skeleton skeletons_[kSkeletonCount] = {};
  std::chrono::steady_clock::time_point frame_time_;
  // The player the cursor was last asked for and when, whose hand it follows
  // and for how many frames they have been gone, the frame it has seen last and
  // the last one with the hand in it.
  uint32_t cursor_asked_id_ = 0;
  std::chrono::steady_clock::time_point cursor_asked_time_;
  uint32_t cursor_tracking_id_ = 0;
  int cursor_missing_frames_ = 0;
  HandCursor cursor_;
  std::chrono::steady_clock::time_point cursor_frame_time_;
  std::chrono::steady_clock::time_point cursor_hand_time_;

  GuideSlot guide_slots_[kSkeletonCount];
  std::chrono::steady_clock::time_point guide_frame_time_;
  uint32_t frames_ = 0;

  FILE* skeleton_log_ = nullptr;
  bool skeleton_log_failed_ = false;
  std::chrono::steady_clock::time_point skeleton_log_start_;
  uint32_t skeleton_log_frames_ = 0;
};

}  // namespace nui
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_NUI_NUI_HUD_H_
