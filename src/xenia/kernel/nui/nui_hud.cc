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

#include "xenia/kernel/nui/nui_hud.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "xenia/base/cvar.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/base/memory.h"
#include "xenia/base/string.h"
#include "xenia/kernel/nui/kinect_camera.h"

DEFINE_path(kinect_skeleton_log, "",
            "Write the skeletons a Kinect title tracks, every frame it hands "
            "them to the system, to this CSV file: each tracked player's "
            "joints with their tracking states.",
            "Kernel");

DEFINE_bool(kinect_guide_gesture, true,
            "Look for the Kinect Guide gesture (left arm held straight out "
            "and down at 45 degrees for 3 seconds) in the skeletons a Kinect "
            "title hands the system, and tell the title as a console does: "
            "most games pause, and on their pause screen open the Kinect "
            "Guide.",
            "Kernel");

namespace xe {
namespace kernel {
namespace nui {

namespace {
// Message 0x2B002: a 48-byte header (runtime version, floor plane, gravity),
// then NUI_SKELETON_DATA for six skeletons.
constexpr uint32_t kSkeletonsOffset = 48;
constexpr uint32_t kSkeletonSize = 448;
// Within NUI_SKELETON_DATA.
constexpr uint32_t kJointPositionsOffset = 32;
constexpr uint32_t kJointStatesOffset = 352;
// NUI_SKELETON_QUALITY flags: clipped at the right, left, top or bottom of
// the view.
constexpr uint32_t kQualityFlagsOffset = 432;
constexpr uint32_t kTrackingStateTracked = 2;
// NUI_SKELETON_POSITION_INDEX.
constexpr int kShoulderCenter = 2;
constexpr int kWristLeft = 6;
constexpr int kHandLeft = 7;
constexpr int kWristRight = 10;
constexpr int kHandRight = 11;
// The hand's reach, around a point just below the shoulders, that spans the
// cursor's range: meters across and down.
constexpr float kReachX = 0.5f;
constexpr float kReachY = 0.4f;
constexpr float kCenterBelowShoulders = 0.15f;
// A hand has to be this much further forward than the other to take over.
constexpr float kHandSwitchDistance = 0.1f;
// Not asked for longer than this, the cursor starts anew at the hand.
constexpr auto kCursorTimeout = std::chrono::seconds(1);
constexpr auto kFrameTimeout = std::chrono::milliseconds(300);

// The Kinect Guide gesture, as xam 17559 looks for it (0x816AC688 and the
// functions it calls). Its settings, set once at 0x81809558.
// The frame's up direction (NUI_SKELETON_FRAME vNormalToGravity) and flags
// (dwFlags) in the message; 0x4 and 0x8 mean seated tracking.
constexpr uint32_t kUpOffset = 0x20;
constexpr uint32_t kFrameFlagsOffset = 0xAB8;
constexpr uint32_t kSeatedFrameFlags = 0x4 | 0x8;
constexpr int kShoulderLeft = 4;
constexpr int kElbowLeft = 5;
constexpr int kHipCenter = 0;
constexpr int kShoulderRight = 8;
constexpr int kElbowRight = 9;
constexpr float kGuideHoldMs = 3000.0f;   // 0x81AD21A4
constexpr float kGuideRearmMs = 1500.0f;  // 0x81AD21A0
// Smoothing of the hands and shoulders, and of the facing direction.
constexpr float kGuideHandSmoothing = 0.1f;       // 0x81AD218C
constexpr float kGuideShoulderSmoothing = 0.05f;  // 0x81AD2190
constexpr float kGuideFacingKeep = 0.05f;         // 0x81AD21F0
// Degrees.
constexpr float kGuideFacingMax = 32.0f;  // 0x81AD21F4
struct GuideLimits {
  float left_across_min, left_across_max;  // in the body's plane
  float left_side_min, left_side_max;      // seen from above
  float left_bend_max;
};
constexpr GuideLimits kGuideStanding = {205.0f, 245.0f, 250.0f, 290.0f, 35.0f};
constexpr GuideLimits kGuideSeated = {205.0f, 275.0f, 245.0f, 295.0f, 40.0f};
constexpr float kGuideRightAcrossMin = 160.0f;  // 0x81AD21B8
constexpr float kGuideRightAcrossMax = 200.0f;  // 0x81AD21BC
constexpr float kGuideRightSideMin = 0.0f;      // 0x81AD21B0
constexpr float kGuideRightSideMax = 360.0f;    // 0x81AD21B4
constexpr float kGuideRightBendMax = 110.0f;    // 0x81AD21AC
constexpr float kGuideLeanMax = 9.0f;           // 0x81AD21A8
// Ours: one stall in the title's frames doesn't count as held time.
constexpr float kGuideFrameMaxMs = 100.0f;
constexpr float kDegrees = 3.14159265f / 180.0f;
}  // namespace

static NuiHud::GuideGestureResult NoGesture(uint32_t frame) {
  NuiHud::GuideGestureResult result;
  result.frame = frame;
  return result;
}

void NuiHud::HideHands(uint8_t* frame) {
  for (int i = 0; i < kSkeletonCount; ++i) {
    uint8_t* states =
        frame + kSkeletonsOffset + i * kSkeletonSize + kJointStatesOffset;
    for (const int joint : {kWristLeft, kHandLeft, kWristRight, kHandRight}) {
      xe::store_and_swap<uint32_t>(states + joint * 4, 0);
    }
  }
}

NuiHud::GuideGestureResult NuiHud::OnSkeletonFrame(const uint8_t* message,
                                                   uint32_t size,
                                                   bool detect_guide_gesture,
                                                   bool seated) {
  if (size && size < kSkeletonsOffset + kSkeletonCount * kSkeletonSize) {
    return NoGesture(frames_);
  }
  std::lock_guard<std::mutex> lock(mutex_);
  for (int i = 0; i < kSkeletonCount; ++i) {
    const uint8_t* data = message + kSkeletonsOffset + i * kSkeletonSize;
    Skeleton& skeleton = skeletons_[i];
    skeleton.state = xe::load_and_swap<uint32_t>(data);
    skeleton.tracking_id = xe::load_and_swap<uint32_t>(data + 4);
    skeleton.enrollment_index = xe::load_and_swap<uint32_t>(data + 8);
    skeleton.user_index = xe::load_and_swap<uint32_t>(data + 12);
    skeleton.quality_flags =
        xe::load_and_swap<uint32_t>(data + kQualityFlagsOffset);
    for (int j = 0; j < kJointCount; ++j) {
      const uint8_t* position = data + kJointPositionsOffset + j * 16;
      skeleton.joints[j].x = xe::load_and_swap<float>(position);
      skeleton.joints[j].y = xe::load_and_swap<float>(position + 4);
      skeleton.joints[j].z = xe::load_and_swap<float>(position + 8);
      skeleton.joints[j].state =
          xe::load_and_swap<uint32_t>(data + kJointStatesOffset + j * 4);
    }
  }
  frame_time_ = std::chrono::steady_clock::now();
  int tracked = 0;
  for (const Skeleton& skeleton : skeletons_) {
    tracked += skeleton.state == kTrackingStateTracked;
  }
  LogKinectTiming("skeleton", tracked);
  LogSkeletons();

  // xam times the frames itself, in ms (0x816AC688).
  float dt_ms = 0.0f;
  if (frames_) {
    dt_ms = std::chrono::duration<float, std::milli>(frame_time_ -
                                                     guide_frame_time_)
                .count();
    dt_ms = std::clamp(dt_ms, 0.0f, kGuideFrameMaxMs);
  }
  guide_frame_time_ = frame_time_;
  const uint32_t frame = frames_++;
  if (!detect_guide_gesture) {
    return NoGesture(frame);
  }
  const Vec3 up = {xe::load_and_swap<float>(message + kUpOffset),
                   xe::load_and_swap<float>(message + kUpOffset + 4),
                   xe::load_and_swap<float>(message + kUpOffset + 8)};
  // Titles send the whole 0xAE0-byte message with a size of 0.
  if (!size || size >= kFrameFlagsOffset + 4) {
    seated |= (xe::load_and_swap<uint32_t>(message + kFrameFlagsOffset) &
               kSeatedFrameFlags) != 0;
  }
  GuideGestureResult result = DetectGuideGesture(dt_ms, up, seated);
  result.frame = frame;
  return result;
}

namespace {
using Vec3 = NuiHud::Vec3;
Vec3 Sub(const Vec3& a, const Vec3& b) {
  return {a.x - b.x, a.y - b.y, a.z - b.z};
}
Vec3 Lerp(const Vec3& from, const Vec3& to, float amount) {
  return {from.x + (to.x - from.x) * amount, from.y + (to.y - from.y) * amount,
          from.z + (to.z - from.z) * amount};
}
float Dot(const Vec3& a, const Vec3& b) {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}
Vec3 Cross(const Vec3& a, const Vec3& b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
// As xam's vector code: a zero vector stays zero.
Vec3 Normalize(const Vec3& v) {
  const float length_squared = Dot(v, v);
  if (length_squared == 0.0f) {
    return v;
  }
  const float scale = 1.0f / std::sqrt(length_squared);
  return {v.x * scale, v.y * scale, v.z * scale};
}
float AngleBetween(const Vec3& a, const Vec3& b) {
  return std::acos(std::clamp(Dot(Normalize(a), Normalize(b)), -1.0f, 1.0f));
}
// atan2 from 0 to 2 pi.
float FullAngle(float y, float x) {
  const float angle = std::atan2(y, x);
  return angle < 0.0f ? angle + 2.0f * 3.14159265f : angle;
}
bool Within(float angle, float min_degrees, float max_degrees) {
  return angle > min_degrees * kDegrees && angle < max_degrees * kDegrees;
}
}  // namespace

void NuiHud::HoldBackGuideGesture(uint32_t ms) {
  std::lock_guard<std::mutex> lock(mutex_);
  for (GuideSlot& slot : guide_slots_) {
    slot.rearm_ms = float(ms);
    slot.hold_ms = 0.0f;
    slot.held = false;
    slot.half_logged = false;
  }
}

bool NuiHud::GuideFacing(GuideSlot& slot, const Skeleton& skeleton,
                         const Vec3& up) {
  if (!skeleton.joints[kShoulderLeft].state ||
      !skeleton.joints[kShoulderRight].state) {
    return false;
  }
  const Joint& left = skeleton.joints[kShoulderLeft];
  const Joint& right = skeleton.joints[kShoulderRight];
  const Vec3 across = {left.x - right.x, left.y - right.y, left.z - right.z};
  if (!(std::sqrt(Dot(across, across)) > 0.0f)) {
    return false;
  }
  const Vec3 facing = Normalize(Cross(up, across));
  slot.forward = Normalize(Lerp(facing, slot.forward, kGuideFacingKeep));
  slot.side = Normalize(Cross(up, slot.forward));
  // Turned toward the sensor, seen from above.
  const Vec3 level = Normalize({facing.x, 0.0f, facing.z});
  return AngleBetween(level, {0.0f, 0.0f, 1.0f}) < kGuideFacingMax * kDegrees;
}

bool NuiHud::GuidePose(GuideSlot& slot, const Skeleton& skeleton,
                       const Vec3& up, bool seated) {
  auto position = [&](int joint) -> Vec3 {
    return {skeleton.joints[joint].x, skeleton.joints[joint].y,
            skeleton.joints[joint].z};
  };
  slot.hand_left =
      Lerp(slot.hand_left, position(kHandLeft), kGuideHandSmoothing);
  slot.shoulder_left = Lerp(slot.shoulder_left, position(kShoulderLeft),
                            kGuideShoulderSmoothing);
  slot.hand_right =
      Lerp(slot.hand_right, position(kHandRight), kGuideHandSmoothing);
  slot.shoulder_right = Lerp(slot.shoulder_right, position(kShoulderRight),
                             kGuideShoulderSmoothing);
  // From each hand up to its shoulder, in the body's directions.
  const Vec3 left = Normalize(Sub(slot.shoulder_left, slot.hand_left));
  const Vec3 right = Normalize(Sub(slot.shoulder_right, slot.hand_right));
  const float left_across = FullAngle(-Dot(slot.side, left), -Dot(up, left));
  const float left_side =
      FullAngle(-Dot(slot.side, left), Dot(slot.forward, left));
  const float right_across = FullAngle(-Dot(slot.side, right), -Dot(up, right));
  const float right_side =
      FullAngle(-Dot(slot.side, right), Dot(slot.forward, right));
  // How far each elbow bends.
  const float left_bend =
      AngleBetween(Sub(position(kElbowLeft), position(kShoulderLeft)),
                   Sub(position(kHandLeft), position(kElbowLeft)));
  const float right_bend =
      AngleBetween(Sub(position(kElbowRight), position(kShoulderRight)),
                   Sub(position(kHandRight), position(kElbowRight)));
  // The body's lean to the side.
  const Vec3 torso = Sub(position(kShoulderCenter), position(kHipCenter));
  const float torso_forward = Dot(torso, slot.forward);
  const Vec3 upright = {torso.x - slot.forward.x * torso_forward,
                        torso.y - slot.forward.y * torso_forward,
                        torso.z - slot.forward.z * torso_forward};
  const float lean = AngleBetween(upright, up);

  const GuideLimits& limits = seated ? kGuideSeated : kGuideStanding;
  const bool left_out =
      Within(left_across, limits.left_across_min, limits.left_across_max) &&
      Within(left_side, limits.left_side_min, limits.left_side_max) &&
      left_bend < limits.left_bend_max * kDegrees;
  bool right_down =
      (Within(right_across, kGuideRightAcrossMin, kGuideRightAcrossMax) &&
       Within(right_side, kGuideRightSideMin, kGuideRightSideMax) &&
       right_bend < kGuideRightBendMax * kDegrees) ||
      !skeleton.joints[kHandRight].state ||
      !skeleton.joints[kShoulderRight].state;
  bool upright_enough = lean < kGuideLeanMax * kDegrees;
  if (seated) {
    if (skeleton.joints[kHandRight].state != kTrackingStateTracked) {
      right_down = true;
    }
    upright_enough = true;
  }
  return right_down && left_out && upright_enough;
}

NuiHud::GuideGestureResult NuiHud::DetectGuideGesture(float dt_ms,
                                                      const Vec3& up,
                                                      bool seated) {
  // 0x8180A0B0: each slot's hold (0x81809FD0); the longest one is reported,
  // and the first to reach the hold time fires.
  GuideGestureResult result;
  for (int i = 0; i < kSkeletonCount; ++i) {
    GuideSlot& slot = guide_slots_[i];
    const Skeleton& skeleton = skeletons_[i];
    slot.rearm_ms = std::max(slot.rearm_ms - dt_ms, 0.0f);
    const bool was_held = slot.held;
    bool counted = false;
    slot.held = false;
    if (skeleton.state == kTrackingStateTracked &&
        GuideFacing(slot, skeleton, up)) {
      slot.held = GuidePose(slot, skeleton, up, seated);
      if (slot.held && slot.rearm_ms == 0.0f) {
        slot.hold_ms += dt_ms;
        counted = true;
      } else if (!was_held) {
        slot.held = false;
      }
    }
    // A pose lost for one frame keeps the time held so far.
    if (!counted && !(skeleton.state == kTrackingStateTracked && was_held)) {
      slot.hold_ms = 0.0f;
      slot.half_logged = false;
    }
    const float progress = slot.hold_ms / kGuideHoldMs;
    if (progress >= 0.5f && !slot.half_logged) {
      slot.half_logged = true;
      XELOGI(
          "Kinect: Guide gesture held half way by tracking ID {:X}, frame "
          "{}",
          skeleton.tracking_id, frames_ - 1);
    }
    if (result.progress < std::min(progress, 1.0f)) {
      result.progress = std::min(progress, 1.0f);
      result.tracking_id = skeleton.tracking_id;
      if (progress >= 1.0f) {
        slot.hold_ms = 0.0f;
        slot.held = false;
        slot.half_logged = false;
        result.seen = true;
        break;
      }
    }
  }
  if (result.seen) {
    // 0x81809738: every player waits before a hold counts again.
    for (GuideSlot& slot : guide_slots_) {
      if (slot.rearm_ms < kGuideRearmMs) {
        slot.hold_ms = 0.0f;
        slot.rearm_ms = kGuideRearmMs;
      }
    }
  }
  return result;
}

void NuiHud::LogSkeletons() {
  if (cvars::kinect_skeleton_log.empty()) {
    return;
  }
  if (!skeleton_log_) {
    if (skeleton_log_failed_) {
      return;
    }
    skeleton_log_ = xe::filesystem::OpenFile(cvars::kinect_skeleton_log, "w");
    if (!skeleton_log_) {
      skeleton_log_failed_ = true;
      XELOGW("Kinect: can't write the skeleton log {}",
             xe::strip_pii(xe::path_to_utf8(cvars::kinect_skeleton_log)));
      return;
    }
    skeleton_log_start_ = frame_time_;
    std::fputs("ms,frame,slot,tracking_id,quality", skeleton_log_);
    for (int j = 0; j < kJointCount; ++j) {
      std::fprintf(skeleton_log_, ",s%d,x%d,y%d,z%d", j, j, j, j);
    }
    std::fputc('\n', skeleton_log_);
  }
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      frame_time_ - skeleton_log_start_)
                      .count();
  for (int i = 0; i < kSkeletonCount; ++i) {
    const Skeleton& skeleton = skeletons_[i];
    if (skeleton.state != kTrackingStateTracked) {
      continue;
    }
    std::fprintf(skeleton_log_, "%lld,%u,%d,%u,%X", static_cast<long long>(ms),
                 skeleton_log_frames_, i, skeleton.tracking_id,
                 skeleton.quality_flags);
    for (const Joint& joint : skeleton.joints) {
      std::fprintf(skeleton_log_, ",%u,%.3f,%.3f,%.3f", joint.state, joint.x,
                   joint.y, joint.z);
    }
    std::fputc('\n', skeleton_log_);
  }
  ++skeleton_log_frames_;
}

NuiHud::~NuiHud() {
  if (skeleton_log_) {
    std::fclose(skeleton_log_);
  }
}

uint32_t NuiHud::cursor_tracking_id() {
  std::lock_guard<std::mutex> lock(mutex_);
  return cursor_tracking_id_;
}

bool NuiHud::GetEnrollmentIndex(uint32_t tracking_id, uint32_t& index_out) {
  std::lock_guard<std::mutex> lock(mutex_);
  for (const Skeleton& skeleton : skeletons_) {
    if (tracking_id && skeleton.tracking_id == tracking_id) {
      index_out = skeleton.enrollment_index;
      return true;
    }
  }
  return false;
}

bool NuiHud::GetUserIndex(uint32_t tracking_id, uint32_t& user_index_out) {
  std::lock_guard<std::mutex> lock(mutex_);
  for (const Skeleton& skeleton : skeletons_) {
    if (tracking_id && skeleton.tracking_id == tracking_id) {
      user_index_out = skeleton.user_index;
      return true;
    }
  }
  return false;
}

uint32_t NuiHud::frame_count() {
  std::lock_guard<std::mutex> lock(mutex_);
  return frames_;
}

bool NuiHud::GetHandCursor(uint32_t tracking_id, float& x_out, float& y_out) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (std::chrono::steady_clock::now() - frame_time_ > kFrameTimeout) {
    return false;
  }
  const Skeleton* skeleton = nullptr;
  for (const Skeleton& candidate : skeletons_) {
    if (candidate.state != kTrackingStateTracked) {
      continue;
    }
    if (candidate.tracking_id == tracking_id) {
      skeleton = &candidate;
      break;
    }
    // Otherwise the player the cursor followed, else the first one.
    if (!skeleton || candidate.tracking_id == cursor_tracking_id_) {
      skeleton = &candidate;
    }
  }
  if (!skeleton) {
    return false;
  }
  if (skeleton->tracking_id != cursor_tracking_id_) {
    cursor_tracking_id_ = skeleton->tracking_id;
    cursor_hand_ = -1;
  }
  const Joint& shoulders = skeleton->joints[kShoulderCenter];
  const Joint& left = skeleton->joints[kHandLeft];
  const Joint& right = skeleton->joints[kHandRight];
  // The hand held out further toward the sensor points.
  const bool left_seen = left.state != 0;
  const bool right_seen = right.state != 0;
  if (!left_seen && !right_seen) {
    return false;
  }
  int hand = cursor_hand_;
  if (hand < 0 || (hand == kHandLeft ? !left_seen : !right_seen)) {
    hand = !left_seen         ? kHandRight
           : !right_seen      ? kHandLeft
           : left.z < right.z ? kHandLeft
                              : kHandRight;
  } else {
    const Joint& current = skeleton->joints[hand];
    const Joint& other = hand == kHandLeft ? right : left;
    if (other.state != 0 && other.z < current.z - kHandSwitchDistance) {
      hand = hand == kHandLeft ? kHandRight : kHandLeft;
    }
  }
  const Joint& pointing = skeleton->joints[hand];
  const auto now = std::chrono::steady_clock::now();
  if (hand != cursor_hand_ || now - cursor_asked_time_ > kCursorTimeout) {
    cursor_hand_ = hand;
    cursor_.Reset();
    cursor_frame_time_ = {};
  }
  if (cursor_frame_time_ != frame_time_) {
    // No farther than the cursor's range, or it would take its time to come
    // back from outside.
    cursor_.AddPosition(
        {std::clamp(pointing.x - shoulders.x, kReachX * -0.5f, kReachX * 0.5f),
         std::clamp(pointing.y - (shoulders.y - kCenterBelowShoulders),
                    kReachY * -0.5f, kReachY * 0.5f)},
        std::chrono::duration<float>(frame_time_ - cursor_frame_time_).count(),
        pointing.state == 1);
    cursor_frame_time_ = frame_time_;
  }
  const HandCursor::Position shown = cursor_.Advance(
      std::chrono::duration<float>(now - cursor_asked_time_).count());
  cursor_asked_time_ = now;
  x_out = std::clamp(0.5f + shown.x / kReachX, 0.0f, 1.0f);
  y_out = std::clamp(0.5f - shown.y / kReachY, 0.0f, 1.0f);
  return true;
}

}  // namespace nui
}  // namespace kernel
}  // namespace xe
