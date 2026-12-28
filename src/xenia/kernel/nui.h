/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_NUI_H_
#define XENIA_KERNEL_NUI_H_

#include <atomic>
#include <cstdint>
#include "xenia/base/byte_order.h"

namespace xe {
namespace kernel {

class NUIController {
  /* NUI Notes:
     - init_flags_:
       - set by 0x2B003
       - set to 0 by title shutdown, alongside version_id
       - known values:
          - 0x40000000
          - 0x200
     - nui_versions_:
       - set by 0x2B003 (XAM and XTL versions)
       - set to 0 by title shutdown, alongside init_flags_
       - must be XAM vesion 5
  */
 public:
  NUIController();
  ~NUIController() = default;

  bool NuiInitialized();
  uint32_t GetNUIDataPtr();
  char GetUnknown2();
  void SetTiltCallback(uint32_t callback);
  // The title's tilt engine, set by XamNuiCameraTiltSetCallback.
  uint32_t GetTiltCallback() const { return tilt_callback_; }
  // Who hears the title's tilt reports, set by
  // XamNuiCameraElevationSetCallback (on a console, the Kinect Tuner).
  void SetTiltStatusListener(uint32_t listener) {
    tilt_status_listener_ = listener;
  }
  uint32_t GetTiltStatusListener() const { return tilt_status_listener_; }
  uint32_t GetEngagedTrackingId();
  void SetEngagedTrackingId(uint32_t tracking_id);
  uint32_t GetInitFlags();
  void SetInitFlags(uint32_t flags);
  uint64_t GetNUIVersion(uint32_t index);
  void SetNUIVersion(uint64_t version, uint32_t index);
  uint64_t GetSessionId();
  void SetSessionId(uint64_t id);
  uint32_t NuiHudCheck(uint64_t tracking_id);

  // Ours: a button on a controller puts the hands on the dashboard away, its
  // own and those of our screens over it, until somebody waves. A console's
  // dashboard ends its hand with a button too, but gives it back by itself when
  // a system screen closes. Only on the dashboard, and only with Kinect on.
  void PutHandsAway();
  void BringHandsBack();
  bool AreHandsAway() const;

 private:
  uint32_t nui_data_ptr = 0x1;  // Meant to be a ptr to a larger structure
  char nui_unknown_2 = 0x1;     // exists at 0x50 within nui data structure
  uint32_t engaged_tracking_id =
      0x0;  // exists at 0x118 within nui data structure
  std::atomic<bool> hands_away_ = false;
  uint64_t session_id = 0x0;
  uint32_t tilt_callback_ = 0x0;
  uint32_t tilt_status_listener_ = 0x0;
  uint32_t init_flags_ = 0x0;
  uint64_t nui_versions_[2] = {};
};

// X_NUI_TILT_STATUS::motor_state, as xam 17559 sets it: 0x1 or 0x2 while the
// motor moves (found by davicarlos for Kixenia,
// https://github.com/davicarlos/kixenia), and 0x10 while xam has forgotten
// the floor: from when it starts the sensor until a title remembers a floor
// with reset.
constexpr uint32_t kNuiTiltMoving = 0x1;
// The motor reports neither stopped nor moving: at its limit, on a model
// 1414.
constexpr uint32_t kNuiTiltMotorOther = 0x4;
constexpr uint32_t kNuiTiltFloorForgotten = 0x10;

struct X_NUI_TILT_STATUS {
  be<uint32_t> buffer_size;
  be<uint32_t> signature;  // 'XtSs'
  // The accelerometer's x, y and z, in its counts (about 819 a g): the latest
  // read, and its means over the last 30 and 60 reads, the last being
  // gravity's direction. y is up with the sensor level, and z grows as it
  // tilts up.
  be<int32_t> accelerometer[3];
  be<int32_t> filtered[3];
  be<int32_t> gravity[3];
  be<uint32_t> motor_state;
  // The floor plane the title last remembered: its normal, and the camera's
  // distance from it in millimeters.
  be<float> floor_normal[3];
  be<float> floor_distance;
  be<uint32_t> unknown_40;
  // Gravity's direction when the floor was remembered, scaled to 1 g.
  be<int32_t> floor_gravity[3];
};
static_assert_size(X_NUI_TILT_STATUS, 0x50);

}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_NUI_H_
