/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// Kinect parts started by dcwestra (https://github.com/dcwestra/xenia-edge).

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <random>
#include <string>

#include "xenia/base/clock.h"
#include "xenia/base/cvar.h"
#include "xenia/base/logging.h"
#include "xenia/cpu/processor.h"
#include "xenia/emulator.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/nui.h"
#include "xenia/kernel/nui/kinect_camera.h"
#include "xenia/kernel/nui/nui_data_store.h"
#include "xenia/kernel/nui/nui_frame_steady.h"
#include "xenia/kernel/nui/nui_hud.h"
#include "xenia/kernel/nui/nui_identity.h"
#include "xenia/kernel/nui/pscam_device.h"
#include "xenia/kernel/util/shim_utils.h"
#include "xenia/kernel/xam/user_profile.h"
#include "xenia/kernel/xam/user_settings.h"
#include "xenia/kernel/xam/user_tracker.h"
#include "xenia/kernel/xam/xam_private.h"
#include "xenia/kernel/xam/xam_state.h"
#include "xenia/kernel/xthread.h"
#include "xenia/memory.h"
#include "xenia/xbox.h"

DECLARE_bool(allow_nui_initialization);

DEFINE_bool(kinect_tilt, true,
            "Let Kinect titles tilt the sensor with its motor, as they do to "
            "find the floor and frame their players.",
            "Kernel");
DEFINE_bool(kinect_tuner_step, true,
            "When a Kinect title opens the Kinect Tuner, let the title's own "
            "Kinect runtime find the floor and the default viewing angle, as "
            "the console's Tuner has it do, and save them in console setting "
            "XCONFIG_CONSOLE_NUI for every title. Off, a message box is shown "
            "instead.",
            "Kernel");
DEFINE_bool(kinect_tuner_step_at_start, false,
            "Run the Kinect Tuner's floor and tilt step once, without a box, "
            "in the first Kinect title of the run that finds the floor, once "
            "its own tilting has ended: a way for a front end to calibrate "
            "the Kinect by starting any Kinect title, and for tests. The "
            "outcome is logged (\"Kinect Tuner\"). Needs kinect_tuner_step.",
            "Kernel");

namespace xe {
namespace kernel {
namespace xam {
// https://web.cs.ucdavis.edu/~okreylos/ResDev/Kinect/MainPage.html

struct X_NUI_DEVICE_STATUS {
  /* Notes:
     - for one side func of XamNuiGetDeviceStatus
       - if some data address is less than zero then tilt_status = it
       - else another func is called and its return can set
     tilt_status = c0051200 or some value involving DetroitDeviceRequest
       - next PsCamDeviceRequest is called and if its return is less than zero
     then camera_status = return of PsCamDeviceRequest
       - else it equals an unknown local_1c
       - finally McaDeviceRequest is called and if its return is less than zero
     then mic_status = return of McaDeviceRequest
       - else it equals an unknown local_14
     - status_bits can be set to status_bits | 0x44 or | 0x40
  */
  xe::be<uint32_t> camera_status;
  xe::be<uint32_t> tilt_status;
  xe::be<uint32_t> mic_status;
  xe::be<uint32_t> status_bits;
};
static_assert_size(X_NUI_DEVICE_STATUS, 0x10);
// X_NUI_DEVICE_STATUS::status_bits bits titles test.
constexpr uint32_t kNuiDeviceStatusPresent = 0x1;
constexpr uint32_t kNuiDeviceStatusReady = 0x2;
// What each part's status and the answer are with no sensor.
constexpr uint32_t kNuiDeviceNotConnected = 0xC000009D;
// The answer with Kinect switched off (allow_nui_initialization).
constexpr uint32_t kNuiDeviceSwitchedOff = 0xC0050006;

uint32_t NuiDeviceStatusFlags(bool look) {
  if (!kernel_state()->nui()->NuiInitialized()) {
    return 0;
  }
  nui::PsCamDevice* camera = kernel_state()->pscam_device();
  const bool missing = look ? !camera->IsAvailable() : camera->IsKnownMissing();
  return missing ? 0 : kNuiDeviceStatusPresent | kNuiDeviceStatusReady;
}

// The camera's, the motor's and the microphones' status, the flags, and the
// worst of the three as the answer (xam 17559, 0x817FC990 and 0x817FC750).
// A sensor that is there and streaming gives 0 for each and flags 3; with
// none, each part and the answer are 0xC000009D and the flags 0. Kinect
// titles (Fable: The Journey) take the sensor as connected only with both
// flags. The console's other states (starting, a part lost, switched off in
// the settings, too hot) aren't told apart here.
dword_result_t XamNuiGetDeviceStatus_entry(
    pointer_t<X_NUI_DEVICE_STATUS> status_ptr) {
  status_ptr.Zero();
  // With Kinect switched off, the answer titles got before there was a
  // sensor to ask.
  if (!cvars::allow_nui_initialization) {
    return kNuiDeviceSwitchedOff;
  }
  const uint32_t flags = NuiDeviceStatusFlags(true);
  if (!flags) {
    status_ptr->camera_status = kNuiDeviceNotConnected;
    status_ptr->tilt_status = kNuiDeviceNotConnected;
    status_ptr->mic_status = kNuiDeviceNotConnected;
    return kNuiDeviceNotConnected;
  }
  status_ptr->status_bits = flags;
  return X_ERROR_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamNuiGetDeviceStatus, kNone, kImplemented);

dword_result_t XamXStudioRequest_entry(dword_t request_type,
                                       lpdword_t result_ptr) {
  // Kinect Studio, a development tool for recording and playing back what a
  // Kinect sees, isn't attached. Kinect titles go to the sensor itself on
  // E_INVALIDARG: on another failure, Fable: The Journey (4D530A1A) never
  // reads the tilt motor's status.
  static bool logged = false;
  if (!logged) {
    logged = true;
    XELOGI("XamXStudioRequest({:X}): no Kinect Studio", uint32_t(request_type));
  }
  return X_E_INVALIDARG;
}
DECLARE_XAM_EXPORT2(XamXStudioRequest, kNone, kStub, kHighFrequency);

// A title's identity runtime says nothing of its own when it gives a player
// up (the console's Kinect ID setup shows one failure page for every cause,
// and its debug texts go nowhere), so the log tells of the questions it asks
// the system on the way: the first two hundred of each kind, then one in
// fifty.
namespace {
bool LogsIdentityQuestion(std::atomic<uint32_t>& asked) {
  const uint32_t count = ++asked;
  return count <= 200 || !(count % 50);
}
}  // namespace

// Which signed-in user a Kinect ID enrollment slot of the title's identity
// runtime is bound to. Among other times, the runtime asks for the slot it
// has just enrolled a player in, before it compares them with the faces saved
// with the profiles.
dword_result_t XamUserNuiGetUserIndex_entry(dword_t slot,
                                            lpdword_t user_index_ptr) {
  // As xam 17559 checks them (0x816DAE00).
  constexpr uint32_t kSlots = 8;
  if (slot >= kSlots || !user_index_ptr) {
    return X_E_INVALIDARG;
  }
  static std::atomic<uint32_t> asked = 0;
  uint32_t user_index;
  const bool bound =
      kernel_state()->nui_identity()->GetUserIndex(slot, user_index) &&
      kernel_state()->xam_state()->GetUserProfile(user_index);
  if (LogsIdentityQuestion(asked)) {
    XELOGI(
        "XamUserNuiGetUserIndex(slot {}): {}", uint32_t(slot),
        bound ? fmt::format("user {}", user_index) : std::string("nobody's"));
  }
  if (!bound) {
    return X_E_NO_SUCH_USER;
  }
  *user_index_ptr = user_index;
  return X_E_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamUserNuiGetUserIndex, kNone, kSketchy);

dword_result_t XamUserNuiGetUserIndexForSignin_entry(lpdword_t user_index) {
  if (!user_index) {
    return X_E_INVALIDARG;
  }

  for (uint32_t i = 0; i < XUserMaxUserCount; i++) {
    auto profile = kernel_state()->xam_state()->GetUserProfile(i);
    if (profile) {
      *user_index = i;
      return X_E_SUCCESS;
    }
  }

  return X_E_FAIL;
}
DECLARE_XAM_EXPORT1(XamUserNuiGetUserIndexForSignin, kNone, kImplemented);

dword_result_t XamUserNuiGetUserIndexForBind_entry(lpdword_t user_index) {
  if (!user_index) {
    return X_E_INVALIDARG;
  }

  return X_E_FAIL;
}
DECLARE_XAM_EXPORT1(XamUserNuiGetUserIndexForBind, kNone, kStub);

struct X_NUI_DEPTH_CALIBRATION {
  uint8_t data[0x30];
};
static_assert_size(X_NUI_DEPTH_CALIBRATION, 0x30);

// What xam 17559 gets back from the camera driver, as it hands it on: the
// driver's status with 0x10000000 set.
uint32_t CameraDriverAnswer(X_STATUS status) {
  return uint32_t(status) | 0x10000000;
}

// The Kinect calibration card's stored result (xam 17559, 0x816F9990: the
// 0x30 bytes of the sensor's flash file 0x3E00, always cleared first). Here
// it's what XamNuiStoreDepthCalibration kept on this computer; the sensor's
// own flash isn't read.
dword_result_t XamNuiGetDepthCalibration_entry(
    pointer_t<X_NUI_DEPTH_CALIBRATION> depth_data) {
  // always cleared before new data written
  std::memset(depth_data, 0, sizeof(X_NUI_DEPTH_CALIBRATION));
  float pair[2];
  if (!kernel_state()->pscam_device()->GetStoredCardCalibration(pair)) {
    return X_STATUS_NO_SUCH_FILE | X_FACILITY_NT_BIT;
  }
  auto* out = reinterpret_cast<xe::be<float>*>(depth_data->data);
  out[0] = pair[0];
  out[1] = pair[1];
  return CameraDriverAnswer(X_STATUS_SUCCESS);
}
DECLARE_XAM_EXPORT1(XamNuiGetDepthCalibration, kNone, kSketchy);

// Stores the Kinect calibration card's result (xam 17559, 0x816F9A50): of
// the 0x30 bytes only the scale and offset are kept, then they're put in
// force at once. The console writes them to the sensor's flash; here they go
// to a file on this computer and the sensor is left as it is. The card
// program counts a negative answer as a failed save.
dword_result_t XamNuiStoreDepthCalibration_entry(
    pointer_t<X_NUI_DEPTH_CALIBRATION> depth_data) {
  if (!depth_data) {
    return X_E_INVALIDARG;
  }
  if (!cvars::allow_nui_initialization) {
    return CameraDriverAnswer(X_E_FAIL);
  }
  auto* pscam = kernel_state()->pscam_device();
  if (!pscam->IsAvailable()) {
    return CameraDriverAnswer(X_STATUS_DEVICE_NOT_CONNECTED);
  }
  const auto* pair = reinterpret_cast<const xe::be<float>*>(depth_data->data);
  if (!pscam->StoreCardCalibration(pair[0], pair[1])) {
    return CameraDriverAnswer(X_STATUS_UNSUCCESSFUL);
  }
  return CameraDriverAnswer(X_STATUS_SUCCESS);
}
DECLARE_XAM_EXPORT1(XamNuiStoreDepthCalibration, kNone, kImplemented);

// The Kinect calibration card's scale and offset the camera driver is using
// now (xam 17559, 0x817FCB40: camera request 0x2C), into two floats. The
// card program reads it as it starts, to put it back if it leaves without
// saving.
dword_result_t XamNuiGetLoadedDepthCalibration_entry(lpvoid_t pair_ptr) {
  if (!pair_ptr) {
    return X_E_INVALIDARG;
  }
  if (!cvars::allow_nui_initialization) {
    return CameraDriverAnswer(X_E_FAIL);
  }
  float pair[2];
  if (!kernel_state()->pscam_device()->GetCardCalibration(pair)) {
    return CameraDriverAnswer(X_STATUS_DEVICE_NOT_CONNECTED);
  }
  auto* out = pair_ptr.as<xe::be<float>*>();
  out[0] = pair[0];
  out[1] = pair[1];
  return CameraDriverAnswer(X_STATUS_SUCCESS);
}
DECLARE_XAM_EXPORT1(XamNuiGetLoadedDepthCalibration, kNone, kImplemented);

// Export 0x86C puts a Kinect calibration card pair in force without storing
// it (xam 17559, 0x817FCAE8: camera request 0x28 with the two floats, no
// write to the sensor). The table's name for it is wrong: the code has
// nothing to do with identity. The calibration card program measures with
// 1 and 0 applied, and puts the pair it read at start back when it leaves.
// E_INVALIDARG without the pair, else the driver's status with 0x10000000
// set.
dword_result_t XamNuiIdentityGetQualityFlagsMessage_entry(lpvoid_t pair_ptr) {
  if (!pair_ptr) {
    return X_E_INVALIDARG;
  }
  if (!cvars::allow_nui_initialization) {
    return CameraDriverAnswer(X_E_FAIL);
  }
  const auto* pair = pair_ptr.as<const xe::be<float>*>();
  if (!kernel_state()->pscam_device()->ApplyCardCalibration(pair[0], pair[1])) {
    return CameraDriverAnswer(X_STATUS_DEVICE_NOT_CONNECTED);
  }
  return CameraDriverAnswer(X_STATUS_SUCCESS);
}
DECLARE_XAM_EXPORT1(XamNuiIdentityGetQualityFlagsMessage, kNone, kImplemented);

// The color camera's lens numbers: focal length across and down, then the
// picture's center, four floats in pixels at 640x480 (xam 17559, 0x816F9B90:
// camera request 0x2E with selector 0x100, buffer, size and where the size
// given back goes, unchecked). The card program sizes its targets with them.
// 0 on success, else the driver's status with 0x10000000 set.
dword_result_t XamNuiGetCameraIntrinsics_entry(lpvoid_t buffer_ptr,
                                               dword_t buffer_size,
                                               lpdword_t size_out_ptr) {
  constexpr uint32_t kLensNumbersSize = 16;
  if (!cvars::allow_nui_initialization) {
    return CameraDriverAnswer(X_E_FAIL);
  }
  if (!buffer_ptr || buffer_size < kLensNumbersSize) {
    return CameraDriverAnswer(X_STATUS_INVALID_PARAMETER);
  }
  float numbers[4];
  if (!kernel_state()->pscam_device()->GetLensNumbers(numbers)) {
    return CameraDriverAnswer(X_STATUS_DEVICE_NOT_CONNECTED);
  }
  auto* out = buffer_ptr.as<xe::be<float>*>();
  for (uint32_t i = 0; i < 4; ++i) {
    out[i] = numbers[i];
  }
  if (size_out_ptr) {
    *size_out_ptr = kLensNumbersSize;
  }
  return X_STATUS_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamNuiGetCameraIntrinsics, kNone, kImplemented);

/* XamNuiCamera Notes
   - most require message calls to xam in 0x0002Bxxx area
*/
// A title's NUI runtime registers its tilt engine here: the callback that
// takes the system's tilt requests (xam 17559 0x816FA128, message 0x2B007).
dword_result_t XamNuiCameraTiltSetCallback_entry(dword_t callback) {
  kernel_state()->nui()->SetTiltCallback(callback);
  return X_ERROR_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamNuiCameraTiltSetCallback, kNone, kImplemented);

// Who hears the title's tilt reports (0x816FA168, message 0x2B00D). On a
// console only the Kinect Tuner registers one. It is kept, not called: when
// and on which thread xam calls it isn't known.
dword_result_t XamNuiCameraElevationSetCallback_entry(dword_t callback) {
  kernel_state()->nui()->SetTiltStatusListener(callback);
  return X_ERROR_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamNuiCameraElevationSetCallback, kNone, kSketchy);

// The Kinect's tilt, which Kinect titles' NUI runtime drives to frame its
// players: when it doesn't know where the floor is, it sweeps the sensor from
// low to high to find it, then aims from the camera's height above it. The
// motor tilts to angles relative to gravity, measured by its accelerometer.
// What xam 17559 hands back, and when it forgets the floor, follow
// davicarlos's reading of it for Kixenia
// (https://github.com/davicarlos/kixenia,
// src/xenia/kernel/xam/xam_nui.cc).
namespace {
constexpr uint32_t kTiltStatusSignature = make_fourcc("XtSs");

// The floor the title remembered last, and gravity's direction then: a unit
// vector, with x the other way round, as xam keeps it.
struct NuiFloor {
  std::mutex mutex;
  float plane[4] = {};
  float gravity[3] = {};
  // The floor's angle less gravity's, in radians, as of the last status.
  float angle_offset = 0.0f;
};
NuiFloor nui_floor;

// A reading of the accelerometer as a unit vector, x the other way round (xam
// 17559, 0x816FA478).
void GravityDirection(const int16_t counts[3], double out[3]) {
  out[0] = -double(counts[0]);
  out[1] = double(counts[1]);
  out[2] = double(counts[2]);
  const double length =
      std::sqrt(out[0] * out[0] + out[1] * out[1] + out[2] * out[2]);
  if (length > 0.0) {
    for (int i = 0; i < 3; ++i) {
      out[i] /= length;
    }
  }
}

// Back to counts, cut toward zero.
void GravityCounts(const double direction[3], xe::be<int32_t> out[3]) {
  constexpr double kCounts = nui::KinectMotor::kCountsPerG;
  out[0] = int32_t(direction[0] * -kCounts);
  out[1] = int32_t(direction[1] * kCounts);
  out[2] = int32_t(direction[2] * kCounts);
}

// Whether xam has forgotten the floor, which the tilt status shows as
// kNuiTiltFloorForgotten. xam 17559 sets it when it starts the sensor, so
// every title starts without a floor, and clears it only when a title
// remembers a floor with reset. Its kernel's motor status also sets it on a
// motor event (bit 2 of its flags); what raises that on a model 1414 isn't
// known, and taking every finished move for it left Kinect Sports (4D5308C9)
// without a floor, so that half isn't done here.
std::atomic<bool> floor_forgotten{false};

nui::KinectMotor* GetTiltMotor() {
  return cvars::kinect_tilt ? kernel_state()->kinect_motor() : nullptr;
}

// As xam 17559 makes it (0x816FAA60). Without a remembered floor, what the
// sensor reads. With one, the readings are turned by what takes the gravity
// kept with the floor onto the floor's normal, so that the angle a title
// works out from them is the camera's against the floor it saw; and both the
// filtered reading and gravity are made from the sensor's filtered one.
X_HRESULT GetTiltStatus(X_NUI_TILT_STATUS& status,
                        nui::KinectMotor::State* sensor_state = nullptr) {
  nui::KinectMotor* motor = GetTiltMotor();
  nui::KinectMotor::State state;
  if (!motor || !motor->GetState(state)) {
    return X_E_DEVICE_NOT_CONNECTED;
  }
  if (sensor_state) {
    *sensor_state = state;
  }
  std::memset(&status, 0, sizeof(status));
  status.buffer_size = sizeof(status);
  status.signature = kTiltStatusSignature;
  uint32_t motor_state = state.status == nui::KinectMotor::TiltStatus::kMoving
                             ? kNuiTiltMoving
                             : 0;
  // xam 17559 sets this for every motor code but 0, 4, 7, 8 and 9
  // (0x816FAEB8); a model 1414's code is its own status byte.
  switch (static_cast<uint8_t>(state.status)) {
    case 0:
    case 4:
    case 7:
    case 8:
    case 9:
      break;
    default:
      motor_state |= kNuiTiltMotorOther;
      break;
  }
  if (floor_forgotten.load()) {
    motor_state |= kNuiTiltFloorForgotten;
  }
  status.motor_state = motor_state;
  std::lock_guard<std::mutex> lock(nui_floor.mutex);
  const double n[3] = {nui_floor.plane[0], nui_floor.plane[1],
                       nui_floor.plane[2]};
  const double g[3] = {nui_floor.gravity[0], nui_floor.gravity[1],
                       nui_floor.gravity[2]};
  for (int i = 0; i < 3; ++i) {
    status.floor_normal[i] = nui_floor.plane[i];
  }
  status.floor_distance = nui_floor.plane[3];
  if (n[0] == 0.0 && n[1] == 0.0 && n[2] == 0.0) {
    for (int i = 0; i < 3; ++i) {
      status.accelerometer[i] = state.accel[i];
      status.filtered[i] = state.filtered[i];
      status.gravity[i] = state.gravity[i];
    }
    GravityCounts(g, status.floor_gravity);
    nui_floor.angle_offset = 0.0f;
    return X_E_SUCCESS;
  }
  // The turn about the axis across both, by the angle between them. xam
  // doesn't keep the cosine within 1, and hands out no numbers past it.
  const double cosine =
      std::clamp(g[0] * n[0] + g[1] * n[1] + g[2] * n[2], -1.0, 1.0);
  const double sine = std::sin(std::acos(cosine));
  double k[3] = {g[1] * n[2] - g[2] * n[1], g[2] * n[0] - g[0] * n[2],
                 g[0] * n[1] - g[1] * n[0]};
  const double k_length = std::sqrt(k[0] * k[0] + k[1] * k[1] + k[2] * k[2]);
  if (k_length > 0.0) {
    for (double& component : k) {
      component /= k_length;
    }
  }
  auto turn = [&](const double v[3], double out[3]) {
    const double along =
        (k[0] * v[0] + k[1] * v[1] + k[2] * v[2]) * (1.0 - cosine);
    const double across[3] = {k[1] * v[2] - k[2] * v[1],
                              k[2] * v[0] - k[0] * v[2],
                              k[0] * v[1] - k[1] * v[0]};
    for (int i = 0; i < 3; ++i) {
      out[i] = v[i] * cosine + across[i] * sine + k[i] * along;
    }
  };
  double direction[3];
  double turned[3];
  GravityDirection(state.accel, direction);
  turn(direction, turned);
  GravityCounts(turned, status.accelerometer);
  GravityDirection(state.filtered, direction);
  turn(direction, turned);
  GravityCounts(turned, status.filtered);
  GravityCounts(turned, status.gravity);
  turn(g, turned);
  GravityCounts(turned, status.floor_gravity);
  nui_floor.angle_offset =
      float(std::atan2(n[2], n[1]) - std::atan2(g[2], g[1]));
  return X_E_SUCCESS;
}

int32_t TiltDegreesFromGravity(const X_NUI_TILT_STATUS& status) {
  return int32_t(std::floor(std::atan2(double(int32_t(status.gravity[2])),
                                       double(int32_t(status.gravity[1]))) *
                                57.29578 +
                            0.5));
}
}  // namespace

void NuiForgetFloor() {
  // As xam 17559 does when it starts the sensor (0x816FA5E8): no floor, no
  // gravity kept with one, and the floor forgotten.
  {
    std::lock_guard<std::mutex> lock(nui_floor.mutex);
    std::memset(nui_floor.plane, 0, sizeof(nui_floor.plane));
    std::memset(nui_floor.gravity, 0, sizeof(nui_floor.gravity));
  }
  if (!floor_forgotten.exchange(true)) {
    XELOGI(
        "Kinect: a title started its Kinect runtime, so the floor is forgotten "
        "until it remembers one");
  }
}

dword_result_t XamNuiCameraTiltGetStatus_entry(
    pointer_t<X_NUI_TILT_STATUS> status_ptr) {
  if (!status_ptr) {
    return X_E_INVALIDARG;
  }
  X_NUI_TILT_STATUS status;
  const X_HRESULT result = GetTiltStatus(status);
  if (XFAILED(result)) {
    return result;
  }
  // As much as the title has room for, with the header; or, in the older
  // form without one, the 40 bytes from the accelerometer to the motor state
  // at the start of its buffer.
  if (status_ptr->signature == kTiltStatusSignature) {
    const uint32_t size =
        std::min<uint32_t>(status_ptr->buffer_size, sizeof(X_NUI_TILT_STATUS));
    status.buffer_size = size;
    std::memcpy(static_cast<X_NUI_TILT_STATUS*>(status_ptr), &status, size);
  } else {
    constexpr size_t kOldFormatSize = 40;
    std::memcpy(static_cast<X_NUI_TILT_STATUS*>(status_ptr),
                reinterpret_cast<const uint8_t*>(&status) +
                    offsetof(X_NUI_TILT_STATUS, accelerometer),
                kOldFormatSize);
  }
  return X_E_SUCCESS;
}
DECLARE_XAM_EXPORT2(XamNuiCameraTiltGetStatus, kNone, kImplemented,
                    kHighFrequency);

// The second output is the motor state's moving bits.
dword_result_t XamNuiCameraElevationGetAngle_entry(lpdword_t angle_ptr,
                                                   lpdword_t status_ptr) {
  if (!angle_ptr) {
    return X_E_INVALIDARG;
  }
  X_NUI_TILT_STATUS status;
  const X_HRESULT result = GetTiltStatus(status);
  if (XSUCCEEDED(result)) {
    *angle_ptr = uint32_t(TiltDegreesFromGravity(status));
    if (status_ptr) {
      *status_ptr = status.motor_state & 3;
    }
  }
  return result;
}
DECLARE_XAM_EXPORT1(XamNuiCameraElevationGetAngle, kNone, kImplemented);

dword_result_t XamNuiCameraElevationSetAngle_entry(int_t degrees) {
  nui::KinectMotor* motor = GetTiltMotor();
  if (!motor) {
    return X_E_DEVICE_NOT_CONNECTED;
  }
  // xam takes the angle kept by the last status from what's asked, radians
  // from degrees as they are, and cuts the rest off (0x816FA0D0): a degree
  // less, or none.
  float offset;
  {
    std::lock_guard<std::mutex> lock(nui_floor.mutex);
    offset = nui_floor.angle_offset;
  }
  const int32_t sent = int32_t(float(int32_t(degrees)) - offset);
  XELOGI("XamNuiCameraElevationSetAngle({}): {} to the sensor",
         int32_t(degrees), sent);
  return motor->SetTilt(sent) ? X_E_SUCCESS : X_E_FAIL;
}
DECLARE_XAM_EXPORT1(XamNuiCameraElevationSetAngle, kNone, kImplemented);

void StartTunerStepAtStart();

// The floor plane of a NUI skeleton frame, by value: its normal, and the
// camera's distance from it in millimeters (0 for no floor). Kept with
// gravity's direction of the moment (xam 17559, 0x816FA618). With reset, the
// floor is no longer forgotten: titles measure it after seeing
// kNuiTiltFloorForgotten, then remember it with reset. As in xam, nothing
// changes if the motor can't be read.
dword_result_t XamNuiCameraRememberFloor_entry(qword_t normal_xy,
                                               qword_t normal_z_distance,
                                               dword_t reset) {
  auto as_float = [](uint32_t bits) {
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
  };
  const float plane[4] = {as_float(uint32_t(normal_xy >> 32)),
                          as_float(uint32_t(normal_xy)),
                          as_float(uint32_t(normal_z_distance >> 32)),
                          as_float(uint32_t(normal_z_distance))};
  // With gravity as the sensor reads it now, not as the status turns it.
  X_NUI_TILT_STATUS status;
  nui::KinectMotor::State state;
  if (XFAILED(GetTiltStatus(status, &state))) {
    return X_E_DEVICE_NOT_CONNECTED;
  }
  double direction[3];
  GravityDirection(state.gravity, direction);
  const float gravity[3] = {float(direction[0]), float(direction[1]),
                            float(direction[2])};
  std::lock_guard<std::mutex> lock(nui_floor.mutex);
  constexpr float kDegrees = 57.29578f;
  const float floor_angle = std::atan2(plane[2], plane[1]) * kDegrees;
  if (std::abs(nui_floor.plane[3] - plane[3]) > 50.0f ||
      std::abs(std::atan2(nui_floor.plane[2], nui_floor.plane[1]) * kDegrees -
               floor_angle) > 1.0f) {
    XELOGI(
        "XamNuiCameraRememberFloor: the camera is {:.0f} mm above the "
        "floor and {:.1f} degrees up by it, {:.1f} by gravity",
        plane[3], floor_angle, std::atan2(gravity[2], gravity[1]) * kDegrees);
  }
  std::memcpy(nui_floor.plane, plane, sizeof(plane));
  std::memcpy(nui_floor.gravity, gravity, sizeof(gravity));
  if (uint32_t(reset) != 0 && floor_forgotten.exchange(false)) {
    XELOGI("XamNuiCameraRememberFloor: the title found the floor again");
  }
  if (cvars::kinect_tuner_step_at_start && plane[3] > 0.0f) {
    StartTunerStepAtStart();
  }
  return X_E_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamNuiCameraRememberFloor, kNone, kImplemented);

// The sensor's serial number: 12 characters and a zero (xam 17559,
// 0x817F99A0). Never the real sensor's, which would let a title tell one
// person's sensor from another's: every sensor answers the same here.
dword_result_t XamNuiGetDeviceSerialNumber_entry(lpvoid_t buffer_ptr,
                                                 dword_t buffer_size) {
  constexpr char kSerialNumber[] = "000000000000";
  constexpr uint32_t kSuccess = 0x10000000;
  constexpr uint32_t kNoSensor = 0xD000009D;
  if (!kernel_state()->kinect_motor()) {
    return kNoSensor;
  }
  if (!buffer_ptr) {
    return X_E_INVALIDARG;
  }
  // Too small a buffer gets an empty string, and no error.
  if (buffer_size < sizeof(kSerialNumber)) {
    if (buffer_size) {
      *buffer_ptr.as<char*>() = 0;
    }
    return 0;
  }
  std::memcpy(buffer_ptr.as<char*>(), kSerialNumber, sizeof(kSerialNumber));
  return kSuccess;
}
DECLARE_XAM_EXPORT1(XamNuiGetDeviceSerialNumber, kNone, kImplemented);

// The sensor's fan rate, one byte. xam 17559 (0x816F9BF0) asks the sensor for
// its property 0x838 and copies the low byte of the value; when it can't read
// it, the caller's byte is left as it was. The camera here has no way to read
// the sensor's properties, so the byte is left as on a failed read.
void XamNuiGetFanRate_entry(lpvoid_t rate_ptr) {}
DECLARE_XAM_EXPORT1(XamNuiGetFanRate, kNone, kStub);

// The system's tilt requests to the running title. On a console xam sends
// each, as one message, to the title's tilt engine (the callback it registered
// with XamNuiCameraTiltSetCallback), which does the work and reports how it
// went with XamNuiCameraTiltReportStatus. Without a tilt controller xam
// answers 0x8007048F and sends nothing (xam 17559: 0x816FA3B8 for 0x2B005,
// 0x816FA418 for 0x2B00A, 0x816FA338 for 0x2B00B). The engine is called here
// on the asking thread, as Kixenia does (davicarlos,
// https://github.com/davicarlos/kixenia, src/xenia/kernel/xam/xam_nui.cc);
// which thread xam calls it on isn't known.
namespace {
constexpr uint32_t kTiltAutoTilt = 0x2B005;
constexpr uint32_t kTiltAutoTiltReport = 0x2B006;
constexpr uint32_t kTiltReverseAutoTilt = 0x2B00A;
constexpr uint32_t kTiltAdjust = 0x2B00B;
constexpr uint32_t kTiltAdjustReport = 0x2B00C;
constexpr uint32_t kTiltStopped = 0x2B009;
// Console setting 7/9's flag for a tilt the Tuner found by itself; a manual
// tilt clears it (Guide.NuiTroubleshooter 0x9011307C).
constexpr uint32_t kConsoleNuiAutoTilt = 0x2;

uint32_t FloatBits(float value) {
  uint32_t bits;
  std::memcpy(&bits, &value, sizeof(bits));
  return bits;
}

float BitsFloat(uint32_t bits) {
  float value;
  std::memcpy(&value, &bits, sizeof(value));
  return value;
}

X_HRESULT CallTitleTiltEngine(uint32_t message, const uint32_t* words,
                              uint32_t word_count) {
  const uint32_t engine = kernel_state()->nui()->GetTiltCallback();
  XThread* thread = XThread::GetCurrentThread();
  if (!engine || !thread) {
    // What a title's engine answers for a message it doesn't take.
    return X_E_UNEXPECTED;
  }
  // A message with no words goes with a null pointer, as xam sends 0x2B009.
  Memory* memory = kernel_state()->memory();
  uint32_t buffer = 0;
  if (word_count) {
    buffer = memory->SystemHeapAlloc(word_count * 4);
    if (!buffer) {
      return X_E_FAIL;
    }
    auto guest = memory->TranslateVirtual<xe::be<uint32_t>*>(buffer);
    for (uint32_t i = 0; i < word_count; ++i) {
      guest[i] = words[i];
    }
  }
  uint64_t args[] = {message, buffer};
  const auto result = X_HRESULT(kernel_state()->processor()->Execute(
      thread->thread_state(), engine, args, xe::countof(args)));
  if (buffer) {
    memory->SystemHeapFree(buffer);
  }
  return result;
}

// The first auto tilt report after the Tuner step asks for one, which is all
// the console's Tuner listens for (Guide.NuiTroubleshooter 0x90112AA0): the
// result, the angle, the distance value and the camera's height in meters.
struct TunerReport {
  std::mutex mutex;
  bool waiting = false;
  bool received = false;
  uint32_t words[4] = {};
};
TunerReport tuner_report;
}  // namespace

// Stops the motor, then tells the title's tilt engine with 0x2B009 (both
// parameters 0) whatever the stop returned, so a tilt the engine is still
// running ends as cancelled instead of going on (xam 17559 0x816FA520). Fruit
// Ninja's engine, for one, then sets its tilt state to cancelled and ends the
// pending request as aborted on its next camera frame.
dword_result_t XamNuiCameraElevationStopMovement_entry() {
  nui::KinectMotor* motor = GetTiltMotor();
  if (!motor) {
    return X_E_DEVICE_NOT_CONNECTED;
  }
  motor->StopTilt();
  CallTitleTiltEngine(kTiltStopped, nullptr, 0);
  return X_E_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamNuiCameraElevationStopMovement, kNone, kImplemented);

// The Kinect Tuner's auto tilt: distance is the value the Tuner keeps in
// console setting 7/9 at +4.
dword_result_t XamNuiCameraElevationAutoTilt_entry(double_t distance) {
  if (!GetTiltMotor()) {
    return X_E_DEVICE_NOT_CONNECTED;
  }
  const uint32_t words[] = {FloatBits(float(double(distance)))};
  return CallTitleTiltEngine(kTiltAutoTilt, words, 1);
}
DECLARE_XAM_EXPORT1(XamNuiCameraElevationAutoTilt, kNone, kImplemented);

// The Tuner's manual tilt, with the angle the player chose.
dword_result_t XamNuiCameraElevationReverseAutoTilt_entry(dword_t angle) {
  if (!GetTiltMotor()) {
    return X_E_DEVICE_NOT_CONNECTED;
  }
  const uint32_t words[] = {uint32_t(angle)};
  return CallTitleTiltEngine(kTiltReverseAutoTilt, words, 1);
}
DECLARE_XAM_EXPORT1(XamNuiCameraElevationReverseAutoTilt, kNone, kImplemented);

// Flags in r3 and two floats in f1 and f2, sent in that order.
dword_result_t XamNuiCameraAdjustTilt_entry(dword_t flags, double_t first,
                                            double_t second) {
  if (!GetTiltMotor()) {
    return X_E_DEVICE_NOT_CONNECTED;
  }
  const uint32_t words[] = {uint32_t(flags), FloatBits(float(double(first))),
                            FloatBits(float(double(second)))};
  return CallTitleTiltEngine(kTiltAdjust, words, 3);
}
DECLARE_XAM_EXPORT1(XamNuiCameraAdjustTilt, kNone, kImplemented);

// The title's engine reports how a system tilt request went: 0x2B006 (0x10
// bytes) for an auto or manual tilt, 0x2B00C (0xE0 bytes) for an adjust. xam
// passes those to the listener and returns any other message unchanged
// (0x816FA1A8).
dword_result_t XamNuiCameraTiltReportStatus_entry(dword_t message,
                                                  lpvoid_t status_ptr) {
  if (message != kTiltAutoTiltReport && message != kTiltAdjustReport) {
    return uint32_t(message);
  }
  if (message == kTiltAutoTiltReport && status_ptr) {
    std::lock_guard<std::mutex> lock(tuner_report.mutex);
    if (tuner_report.waiting && !tuner_report.received) {
      auto words = status_ptr.as<xe::be<uint32_t>*>();
      for (int i = 0; i < 4; ++i) {
        tuner_report.words[i] = words[i];
      }
      tuner_report.received = true;
    }
  }
  return X_E_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamNuiCameraTiltReportStatus, kNone, kImplemented);

// The console Kinect Tuner's floor and tilt step, done the way the Tuner does
// it (Guide.NuiTroubleshooter, its script and 0x90113020): it reads console
// setting 7/9, asks the title's tilt engine for an auto tilt with the
// distance value kept there, takes the first report, and gives up after 45 s
// (checking every 3 s). On success, with the camera at least 0.6 m above the
// floor, it writes 7/9 back with flag 0x2 (auto tilt), the reported distance
// value as a whole number at +4 and the motor's angle at +8, and keeps the
// rest. A setting never written is taken as all zeros.
bool xeXamNuiCanRunTunerStep() {
  X_NUI_TILT_STATUS status;
  return cvars::kinect_tuner_step && GetTiltMotor() &&
         XSUCCEEDED(GetTiltStatus(status)) &&
         kernel_state()->nui()->GetTiltCallback();
}

TunerStepResult xeXamNuiRunTunerStep() {
  TunerStepResult step;
  XThread* thread = XThread::GetCurrentThread();
  X_NUI_TILT_STATUS status;
  if (!thread || !xeXamNuiCanRunTunerStep()) {
    return step;
  }

  XConfig* xconfig = kernel_state()->xconfig();
  constexpr uint32_t kSize = 0x1C;
  uint8_t setting[kSize] = {};
  if (xconfig->GetSettingSize(XCONFIG_CONSOLE_CATEGORY, XCONFIG_CONSOLE_NUI) ==
      kSize) {
    xconfig->ReadSetting(XCONFIG_CONSOLE_CATEGORY, XCONFIG_CONSOLE_NUI,
                         setting);
  }
  const int32_t distance =
      int32_t(BitsFloat(xe::load_and_swap<uint32_t>(setting + 4)));

  {
    std::lock_guard<std::mutex> lock(tuner_report.mutex);
    tuner_report.waiting = true;
    tuner_report.received = false;
  }
  const uint32_t words[] = {FloatBits(float(distance))};
  const X_HRESULT asked = CallTitleTiltEngine(kTiltAutoTilt, words, 1);
  XELOGI("Kinect Tuner: auto tilt asked with distance {}: {:08X}", distance,
         uint32_t(asked));
  bool received = false;
  uint32_t report[4] = {};
  if (XSUCCEEDED(asked)) {
    constexpr int kTimeoutMs = 45000;
    constexpr int kPollMs = 100;
    for (int waited = 0; waited < kTimeoutMs && !received; waited += kPollMs) {
      thread->Delay(0, 0, uint64_t(-int64_t(kPollMs) * 10000));
      std::lock_guard<std::mutex> lock(tuner_report.mutex);
      received = tuner_report.received;
      std::memcpy(report, tuner_report.words, sizeof(report));
    }
    if (!received) {
      // The Tuner then stops the motor through xam, which also tells the
      // title's engine, so its auto tilt ends instead of going on.
      XamNuiCameraElevationStopMovement_entry();
    }
  }
  {
    std::lock_guard<std::mutex> lock(tuner_report.mutex);
    tuner_report.waiting = false;
  }
  if (!received) {
    step.outcome = XSUCCEEDED(asked) ? TunerStepOutcome::kTimedOut
                                     : TunerStepOutcome::kRefused;
    XELOGI("Kinect Tuner: no auto tilt report; nothing saved");
    return step;
  }
  const float camera_height = BitsFloat(report[3]);
  XELOGI(
      "Kinect Tuner: auto tilt result {}, angle {}, distance {}, camera "
      "{:.2f} m up",
      report[0], int32_t(report[1]), BitsFloat(report[2]), camera_height);
  if (report[0] != 0) {
    step.outcome = TunerStepOutcome::kFailed;
    return step;
  }
  // The Tuner's "sensor too low".
  if (camera_height < 0.6f) {
    step.outcome = TunerStepOutcome::kTooLow;
    return step;
  }
  if (XFAILED(GetTiltStatus(status))) {
    step.outcome = TunerStepOutcome::kFailed;
    return step;
  }
  const int32_t angle = TiltDegreesFromGravity(status);
  xe::store_and_swap<uint32_t>(
      setting, xe::load_and_swap<uint32_t>(setting) | kConsoleNuiAutoTilt);
  xe::store_and_swap<uint32_t>(setting + 4,
                               FloatBits(float(int32_t(BitsFloat(report[2])))));
  xe::store_and_swap<uint32_t>(setting + 8, uint32_t(angle));
  if (!xconfig->WriteStoredSetting(XCONFIG_CONSOLE_CATEGORY,
                                   XCONFIG_CONSOLE_NUI, setting, kSize)) {
    step.outcome = TunerStepOutcome::kFailed;
    return step;
  }
  step.outcome = TunerStepOutcome::kSaved;
  step.angle = angle;
  XELOGI("Kinect Tuner: saved, distance value {}, angle {}",
         int32_t(BitsFloat(report[2])), angle);
  return step;
}

// kinect_tuner_step_at_start: on a thread of its own, as titles' engines are
// called for the system elsewhere (NuiIdentity::CallHandler). It waits for
// the motor to be still for 3 s (at most a minute), then runs the step,
// trying again every 2 s while the title's engine is busy (at most 5 times).
void StartTunerStepAtStart() {
  static std::atomic<bool> started{false};
  if (started.exchange(true)) {
    return;
  }
  KernelState* state = kernel_state();
  // Kept for the run, and never destroyed after the kernel is.
  static auto* thread = new object_ref<XHostThread>();
  *thread = object_ref<XHostThread>(new XHostThread(
      state, 64 * 1024, 0,
      []() {
        XThread* self = XThread::GetCurrentThread();
        auto sleep_ms = [self](int ms) {
          self->Delay(0, 0, uint64_t(-int64_t(ms) * 10000));
        };
        int still_ms = 0;
        for (int waited = 0; waited < 60000 && still_ms < 3000; waited += 100) {
          sleep_ms(100);
          X_NUI_TILT_STATUS status;
          if (XFAILED(GetTiltStatus(status))) {
            return 0;
          }
          still_ms = (status.motor_state & kNuiTiltMoving) ? 0 : still_ms + 100;
        }
        for (int attempt = 1; attempt <= 5; ++attempt) {
          const TunerStepResult step = xeXamNuiRunTunerStep();
          XELOGI("Kinect Tuner: at start, try {}: outcome {}", attempt,
                 int(step.outcome));
          if (step.outcome != TunerStepOutcome::kRefused) {
            break;
          }
          sleep_ms(2000);
        }
        return 0;
      },
      state->GetSystemProcess()));
  (*thread)->set_name("Kinect Tuner step");
  (*thread)->Create();
}

dword_result_t XamNuiCameraGetTiltControllerType_entry() {
  /* Notes:
     - Earlier decompile notes: DetroitDeviceRequest and
       (LZCOUNT(result) << 0x20) >> 0x25.
  */
  // TODO(boma): Get the controller type from connected device.
  // Currently only reports no controller or type 1.
  const bool kinect_initialized =
      kernel_state()->xconfig()->ReadSetting<uint32_t>(
          X_CONFIG_CATEGORY::XCONFIG_USER_CATEGORY, XCONFIG_USER_RETAIL_FLAGS) &
      X_RETAIL_FLAGS::KinectInitialized;
  return kinect_initialized;
}
DECLARE_XAM_EXPORT1(XamNuiCameraGetTiltControllerType, kNone, kStub);

dword_result_t XamNuiCameraSetFlags_entry(qword_t unk1, dword_t unk2) {
  X_STATUS result = X_E_DEVICE_NOT_CONNECTED;
  int controller_type = XamNuiCameraGetTiltControllerType_entry();

  if (controller_type == 1) {
    X_NUI_TILT_STATUS tilt_status = {};
    tilt_status.buffer_size = sizeof(tilt_status);
    tilt_status.signature = make_fourcc("XtSs");  // (XtSs)?
    result = XamNuiCameraTiltGetStatus_entry(&tilt_status);
    if (!XSUCCEEDED(result)) {
      return result;
    }
    // TODO(knuckleslee): Apply the flags once their meaning is known.
    return X_E_FAIL;  // until implementation improves
  }
  if (controller_type == 2) {
    return X_ERROR_SUCCESS;
  }
  if (controller_type >= 3) {
    return X_E_FAIL;  // until implementation improves
  }
  return result;
}
DECLARE_XAM_EXPORT1(XamNuiCameraSetFlags, kNone, kStub);

dword_result_t XamIsNuiUIActive_entry() {
  return kernel_state()->xam_state()->is_xam_dialog_present_.load();
}
DECLARE_XAM_EXPORT1(XamIsNuiUIActive, kNone, kImplemented);

// The ready flag of XamNuiGetDeviceStatus (xam 17559, 0x817F9988).
dword_result_t XamNuiIsDeviceReady_entry() {
  return (NuiDeviceStatusFlags(true) & kNuiDeviceStatusReady) != 0;
}
DECLARE_XAM_EXPORT1(XamNuiIsDeviceReady, kNone, kImplemented);

// Ours, not the console's: whether the dashboard should leave out its hand
// routine for this picture, as it has had this body already. It runs the
// routine (dashnui.xex 0x9E781CC8) once for every picture it draws, about 60 a
// second, and bodies come 30 times a second. The routine's rules count calls,
// so with every body handed to it twice a hand that jumps shows more than twice
// as far. Right before the routine it asks whether automation is on, and leaves
// the routine out if so (dash.xex 17559, 0x927727F8); the cursor goes on being
// drawn. Only that one question is answered so, and only for the dashboard.
static bool DashboardHadThisBody(const ppc_context_t& ctx) {
  constexpr uint32_t kDashboardTitleId = 0xFFFE07D1;
  constexpr uint32_t kAskedFrom = 0x927727FC;
  // The body the routine is about to get, copied there just before.
  constexpr uint32_t kFrame = 0x92A75FE0;
  constexpr uint32_t kFrameSize = 0xAE0;
  // With no new body for this long the routine runs all the same, so that it
  // can let go of a hand.
  constexpr uint32_t kLongestMs = 100;
  if (static_cast<uint32_t>(ctx->lr) != kAskedFrom ||
      static_cast<uint32_t>(ctx->r[31]) != kFrame ||
      !cvars::allow_nui_initialization ||
      kernel_state()->title_id() != kDashboardTitleId) {
    return false;
  }
  static std::mutex mutex;
  static uint8_t last[kFrameSize] = {};
  static uint32_t last_ms = 0;
  static uint32_t asked = 0;
  static uint32_t left_out = 0;
  std::lock_guard<std::mutex> lock(mutex);
  const uint8_t* frame = kernel_memory()->TranslateVirtual(kFrame);
  const uint32_t now = Clock::QueryGuestUptimeMillis();
  const bool had =
      now - last_ms < kLongestMs && !std::memcmp(last, frame, kFrameSize);
  if (!had) {
    std::memcpy(last, frame, kFrameSize);
    last_ms = now;
  }
  left_out += had;
  if (++asked == 900) {
    XELOGI("Kinect: the dashboard's hand routine left out in {} of {} pictures",
           left_out, asked);
    asked = left_out = 0;
  }
  return had;
}

dword_result_t XamIsNuiAutomationEnabled_entry(unknown_t unk1, unknown_t unk2,
                                               const ppc_context_t& ctx) {
  /* Notes:
     - XamIsNuiAutomationEnabled = XamIsNatalPlaybackEnabled
     - Always returns X_E_SUCCESS? Maybe check later versions
     - Recieves param but never interacts with them
     - No Operations
  */
  return DashboardHadThisBody(ctx) ? 1 : X_ERROR_SUCCESS;
}
DECLARE_XAM_EXPORT2(XamIsNuiAutomationEnabled, kNone, kStub, kHighFrequency);

dword_result_t XamIsNatalPlaybackEnabled_entry(unknown_t unk1, unknown_t unk2) {
  /* Notes:
     - XamIsNuiAutomationEnabled = XamIsNatalPlaybackEnabled
     - Always returns X_E_SUCCESS? Maybe check later versions
     - Recieves param but never interacts with them
     - No Operations
  */
  return X_ERROR_SUCCESS;
}
DECLARE_XAM_EXPORT2(XamIsNatalPlaybackEnabled, kNone, kStub, kHighFrequency);

// Console setting 7/9's flag for the Kinect's microphones switched off for
// chat, set by the Kinect Tuner's sound part through XamNuiEnableChatMic.
constexpr uint32_t kConsoleNuiChatMicOff = 0x8;
constexpr uint32_t kConsoleNuiSize = 0x1C;

static bool ReadConsoleNuiSetting(uint8_t* setting) {
  XConfig* xconfig = kernel_state()->xconfig();
  if (xconfig->GetSettingSize(XCONFIG_CONSOLE_CATEGORY, XCONFIG_CONSOLE_NUI) !=
      kConsoleNuiSize) {
    return false;
  }
  xconfig->ReadSetting(XCONFIG_CONSOLE_CATEGORY, XCONFIG_CONSOLE_NUI, setting);
  return true;
}

// Whether the Kinect's microphones may be used for chat: TRUE unless flag 0x8
// of console setting 7/9 is set, and TRUE if the setting can't be read (xam
// 17559 0x816F9E90). A console never switched off answers TRUE.
dword_result_t XamNuiIsChatMicEnabled_entry() {
  // With Kinect switched off there are no microphones to chat through.
  if (!cvars::allow_nui_initialization) {
    return 0;
  }
  uint8_t setting[kConsoleNuiSize] = {};
  if (!ReadConsoleNuiSetting(setting)) {
    return 1;
  }
  return (xe::load_and_swap<uint32_t>(setting) & kConsoleNuiChatMicOff) ? 0 : 1;
}
DECLARE_XAM_EXPORT1(XamNuiIsChatMicEnabled, kNone, kImplemented);

// Switches the microphones for chat on or off in console setting 7/9, written
// back only if it could be read (xam 17559 0x816F9ED8, through 0x816F9C38).
// xam then sends the microphone array a request with McaDeviceRequest and
// answers its status; that request isn't read, so it isn't sent here and the
// answer is success. xam's own caller ignores it.
dword_result_t XamNuiEnableChatMic_entry(dword_t enable) {
  uint8_t setting[kConsoleNuiSize] = {};
  if (ReadConsoleNuiSetting(setting)) {
    uint32_t flags = xe::load_and_swap<uint32_t>(setting);
    flags = enable ? (flags & ~kConsoleNuiChatMicOff)
                   : (flags | kConsoleNuiChatMicOff);
    xe::store_and_swap<uint32_t>(setting, flags);
    kernel_state()->xconfig()->WriteStoredSetting(XCONFIG_CONSOLE_CATEGORY,
                                                  XCONFIG_CONSOLE_NUI, setting,
                                                  kConsoleNuiSize);
  }
  XELOGI("Kinect: chat microphone {}", enable ? "on" : "off");
  return X_ERROR_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamNuiEnableChatMic, kNone, kImplemented);

// A usage report that the Kinect's settings changed, sent by the Kinect
// Tuner. xam 17559 (0x816B40D0) first asks a system app whether reports are
// taken, then fills in each value it wasn't given (the play space, the chat
// microphone, a speech setting) and hands them to a report session only if
// one was started. None is here, so nothing is sent.
void XamReportKinectSettingsChangedEvent_entry(dword_t reason, lpdword_t first,
                                               lpdword_t chat_mic,
                                               lpdword_t third) {
  XELOGI("Kinect: settings changed report {:X}, not kept", uint32_t(reason));
}
DECLARE_XAM_EXPORT1(XamReportKinectSettingsChangedEvent, kNone, kStub);

/* HUD Notes:
   - XamNuiHudGetEngagedTrackingID, XamNuiHudIsEnabled,
   XamNuiHudSetEngagedTrackingID, XamNuiHudInterpretFrame, and
   XamNuiHudGetEngagedEnrollmentIndex all utilize the same data address
*/
dword_result_t XamNuiHudSetEngagedTrackingID_entry(dword_t id) {
  auto nui_ = kernel_state()->nui();
  if (id) {
    if (!nui_->GetNUIDataPtr()) {
      return X_E_FAIL;
    }
    if (nui_->GetEngagedTrackingId() != id) {
      XELOGI("Kinect: player {} now has the title's hand cursor", uint32_t(id));
    }
    nui_->SetEngagedTrackingId(id);
    // The dashboard only does this for a wave (dash.xex 17559 0x92184108).
    nui_->BringHandsBack();
  }

  return X_STATUS_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamNuiHudSetEngagedTrackingID, kNone, kImplemented);

qword_result_t XamNuiHudGetEngagedTrackingID_entry() {
  auto nui_ = kernel_state()->nui();
  if (nui_->GetNUIDataPtr()) {
    return nui_->GetEngagedTrackingId();
  }

  return X_STATUS_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamNuiHudGetEngagedTrackingID, kNone, kImplemented);

dword_result_t XamNuiHudIsEnabled_entry() {
  auto nui_ = kernel_state()->nui();
  bool result = XamNuiIsDeviceReady_entry();
  if (nui_->GetNUIDataPtr() && nui_->GetUnknown2() && result) {
    return true;
  }
  return false;
}
DECLARE_XAM_EXPORT1(XamNuiHudIsEnabled, kNone, kImplemented);

dword_result_t XamNuiHudGetInitializeFlags_entry() {
  return kernel_state()->nui()->GetInitFlags();
}
DECLARE_XAM_EXPORT1(XamNuiHudGetInitializeFlags, kNone, kImplemented);

void XamNuiHudGetVersions_entry(lpqword_t xam_version_ptr,
                                lpqword_t xtl_version_ptr) {
  auto nui_ = kernel_state()->nui();
  if (xam_version_ptr) {
    *xam_version_ptr = nui_->GetNUIVersion(0);
  }
  if (xtl_version_ptr) {
    *xtl_version_ptr = nui_->GetNUIVersion(1);
  }
}
DECLARE_XAM_EXPORT1(XamNuiHudGetVersions, kNone, kImplemented);

/* XamNuiIdentity Notes:
   - most require message calls to xam in 0x0002Cxxx area
*/
qword_result_t XamNuiIdentityGetSessionId_entry() {
  // Eight random bytes, made the first time they're asked for and kept until
  // the console is switched off (xam 17559, 0x8180DAC8); here for as long as
  // the emulator runs, also from one title to the next. A title's identity
  // runtime keeps what it learned of the players in view under this number,
  // for the next title to go on with. Under another number it starts again
  // from the faces saved with the profiles, which is how a player is known
  // after the console was off.
  static const uint64_t session_id = []() {
    std::random_device random;
    uint64_t made;
    do {
      made = uint64_t(random()) << 32 | random();
    } while (!made);
    XELOGI("NUI identity: a new session number for this start");
    return made;
  }();
  kernel_state()->nui()->SetSessionId(session_id);
  // The runtime asks from a few places of its own, among them as it starts,
  // as it loads and saves what it knows of the players, and most times a job
  // of enrolling or identifying a player has ended (read in the console's
  // Kinect ID setup, 17559). So the caller's return address tells what it has
  // just done.
  static std::atomic<uint32_t> asked = 0;
  if (LogsIdentityQuestion(asked)) {
    const XThread* thread = XThread::GetCurrentThread();
    XELOGI("XamNuiIdentityGetSessionId from {:08X}",
           thread ? uint32_t(thread->thread_state()->context()->lr) : 0);
  }
  return session_id;
}
DECLARE_XAM_EXPORT1(XamNuiIdentityGetSessionId, kNone, kImplemented);

dword_result_t XamNuiIdentityEnrollForSignIn_entry(dword_t unk1, qword_t unk2,
                                                   qword_t unk3, dword_t unk4) {
  /* Notes:
     - Decompiler issues so double check
  */
  if (XamNuiHudIsEnabled_entry() == false) {
    return X_E_FAIL;
  }
  // buffer [2]
  // buffer[0] = unk
  // var = unk4
  // return func(0xfe,0x2c010,buffer,0xc,unk3);
  return X_E_FAIL;
}
DECLARE_XAM_EXPORT1(XamNuiIdentityEnrollForSignIn, kNone, kStub);

dword_result_t XamNuiIdentityAbort_entry(dword_t unk) {
  if (XamNuiHudIsEnabled_entry() == false) {
    return X_E_FAIL;
  }
  // buffer [4]
  // buffer[0] = unk
  // return func(0xfe,0x2c00e,buffer,4,0)
  return X_E_FAIL;
}
DECLARE_XAM_EXPORT1(XamNuiIdentityAbort, kNone, kStub);

// A profile's biometric (Kinect ID) data, which Kinect titles' identity
// runtime writes when it enrolls a player and reads to recognize them.
static X_RESULT CompleteBiometricRequest(uint32_t overlapped_ptr,
                                         X_RESULT result) {
  if (overlapped_ptr) {
    kernel_state()->CompleteOverlappedImmediate(overlapped_ptr, result);
    return X_ERROR_IO_PENDING;
  }
  return result;
}

dword_result_t XamReadBiometricData_entry(qword_t xuid, lpdword_t version_ptr,
                                          lpvoid_t buffer_ptr,
                                          lpdword_t size_ptr,
                                          dword_t overlapped_ptr) {
  if (!size_ptr) {
    return CompleteBiometricRequest(overlapped_ptr, X_ERROR_INVALID_PARAMETER);
  }
  uint64_t version = 0;
  std::vector<uint8_t> data;
  if (!kernel_state()->nui_data_store()->Read(
          nui::NuiDataStore::Kind::kProfileBiometric,
          nui::NuiDataStore::ProfileKey(xuid), version, data)) {
    return CompleteBiometricRequest(overlapped_ptr, X_ERROR_NOT_FOUND);
  }
  if (version_ptr) {
    *version_ptr = uint32_t(version);
  }
  const uint32_t capacity = *size_ptr;
  *size_ptr = uint32_t(data.size());
  if (!buffer_ptr || capacity < data.size()) {
    return CompleteBiometricRequest(overlapped_ptr,
                                    X_ERROR_INSUFFICIENT_BUFFER);
  }
  std::memcpy(buffer_ptr, data.data(), data.size());
  return CompleteBiometricRequest(overlapped_ptr, X_ERROR_SUCCESS);
}
DECLARE_XAM_EXPORT1(XamReadBiometricData, kUserProfiles, kImplemented);

dword_result_t XamWriteBiometricData_entry(qword_t xuid, lpdword_t version_ptr,
                                           lpvoid_t buffer_ptr,
                                           lpdword_t size_ptr,
                                           dword_t overlapped_ptr) {
  if (!version_ptr || !size_ptr || (*size_ptr && !buffer_ptr)) {
    return CompleteBiometricRequest(overlapped_ptr, X_ERROR_INVALID_PARAMETER);
  }
  XELOGI("XamWriteBiometricData({:016X}): version {:X}, {} bytes",
         uint64_t(xuid), uint32_t(*version_ptr), uint32_t(*size_ptr));
  const bool written = kernel_state()->nui_data_store()->Write(
      nui::NuiDataStore::Kind::kProfileBiometric,
      nui::NuiDataStore::ProfileKey(xuid), *version_ptr,
      buffer_ptr.as<const uint8_t*>(), *size_ptr);
  return CompleteBiometricRequest(
      overlapped_ptr, written ? X_ERROR_SUCCESS : X_ERROR_FUNCTION_FAILED);
}
DECLARE_XAM_EXPORT1(XamWriteBiometricData, kUserProfiles, kImplemented);

// Whether the profile signs in with Kinect ID: the console keeps it in the
// profile's XPROFILE_NUI_BIOMETRIC_SIGNIN setting. The Kinect ID setup turns
// it on once it has written the player's biometric data, and turning it off
// deletes that data and the profile's entry in the identity runtime's store
// (app message 0x2A009), as xam 17559 does (0x816DE380).
dword_result_t XamUserNuiEnableBiometric_entry(dword_t user_index,
                                               int_t enable) {
  if (user_index >= XUserMaxUserCount) {
    return X_E_INVALIDARG;
  }
  XELOGI("XamUserNuiEnableBiometric({}, {})", uint32_t(user_index),
         int32_t(enable));
  auto* xam = kernel_state()->xam_state();
  const auto* profile = xam->GetUserProfile(uint32_t(user_index));
  if (!profile) {
    // The console doesn't fail for a user nobody is signed in as.
    return X_E_SUCCESS;
  }
  const UserSetting setting(UserSettingId::XPROFILE_NUI_BIOMETRIC_SIGNIN,
                            int32_t(enable ? 1 : 0));
  xam->user_tracker()->UpsertSetting(profile->xuid(), kDashboardID, &setting);
  if (!enable) {
    nui::NuiDataStore* store = kernel_state()->nui_data_store();
    const std::string key = nui::NuiDataStore::ProfileKey(profile->xuid());
    store->Delete(nui::NuiDataStore::Kind::kProfileBiometric, key);
    store->Delete(nui::NuiDataStore::Kind::kProfileCache, key);
  }
  return X_E_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamUserNuiEnableBiometric, kNone, kImplemented);

// As xam 17559 does (0x816DAEE0): the profile's setting, FALSE for a user
// with no profile.
dword_result_t XamUserNuiIsBiometricEnabled_entry(dword_t user_index) {
  if (user_index >= XUserMaxUserCount) {
    return 0;
  }
  auto* xam = kernel_state()->xam_state();
  auto* profile = xam->GetUserProfile(uint32_t(user_index));
  if (!profile) {
    return 0;
  }
  const auto setting = xam->user_tracker()->GetSetting(
      profile, kDashboardID,
      uint32_t(UserSettingId::XPROFILE_NUI_BIOMETRIC_SIGNIN));
  return setting && uint32_t(setting->get_data()->data.u32) != 0 ? 1 : 0;
}
DECLARE_XAM_EXPORT1(XamUserNuiIsBiometricEnabled, kNone, kImplemented);

dword_result_t XamUserNuiGetEnrollmentIndex_entry(dword_t user_index,
                                                  lpdword_t index_ptr) {
  // Which of the identity runtime's enrollments is the profile's, for one
  // the console has already matched. As xam 17559 does (0x816DADA8), an
  // unbound user gets nui::NuiIdentity::kAnswerNobody.
  if (user_index >= XUserMaxUserCount || !index_ptr) {
    return X_E_INVALIDARG;
  }
  static std::atomic<uint32_t> asked = 0;
  uint32_t slot;
  const bool bound = kernel_state()->nui_identity()->GetSlot(user_index, slot);
  if (LogsIdentityQuestion(asked)) {
    XELOGI("XamUserNuiGetEnrollmentIndex(user {}): {}", uint32_t(user_index),
           bound ? fmt::format("slot {}", slot) : std::string("no slot"));
  }
  if (!bound) {
    *index_ptr = nui::NuiIdentity::kAnswerNobody;
    return X_E_NO_SUCH_USER;
  }
  *index_ptr = slot;
  return X_E_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamUserNuiGetEnrollmentIndex, kNone, kImplemented);

// Lets go of the user's enrollment, as xam 17559 does (0x816DAE88). The
// Kinect ID setup does this before it enrolls a player again.
dword_result_t XamUserNuiUnbind_entry(dword_t user_index) {
  if (user_index >= XUserMaxUserCount) {
    return X_E_INVALIDARG;
  }
  const bool unbound = kernel_state()->nui_identity()->UnbindUser(user_index);
  XELOGI("XamUserNuiUnbind({}): {}", uint32_t(user_index),
         unbound ? "unbound" : "no slot bound");
  return unbound ? X_E_SUCCESS : X_E_NO_SUCH_USER;
}
DECLARE_XAM_EXPORT1(XamUserNuiUnbind, kNone, kImplemented);

// What XamNuiPlayerEngagementUpdate tells the caller about a skeleton frame:
// the engaged player, if the frame has them, and the tracked players.
struct X_NUI_PLAYER_ENGAGEMENT_UPDATE {
  xe::be<uint32_t> engaged_tracking_id;
  xe::be<uint32_t> engaged_index;
  xe::be<uint32_t> engaged_user_index;
  xe::be<uint32_t> engaged_enrollment_index;
  xe::be<uint32_t> tracked_count;
  xe::be<uint32_t> tracked_indices[2];
};
static_assert_size(X_NUI_PLAYER_ENGAGEMENT_UPDATE, 0x1C);

// A skeleton frame as titles hand it to the system (message 0x2B002): a
// 0x30-byte header, then six NUI_SKELETON_DATA of 0x1C0 bytes. The system's
// own frame is longer, with the tracking IDs it wants the tracker to follow
// at +0xACC and +0xAD0.
constexpr uint32_t kNuiFrameSkeletons = 0x30;
constexpr uint32_t kNuiFrameChosenIds = 0xACC;
constexpr uint32_t kNuiSkeletonCount = 6;
constexpr uint32_t kNuiSkeletonSize = 0x1C0;
constexpr uint32_t kNuiSkeletonTracked = 2;

// Counts the frame's tracked players and finds the engaged one, as xam 17559
// does (0x8198B1E8, export 0x892). It also picks the two players the tracker
// is to follow, the closest across the floor with 0.3 m off for one already
// tracked and the engaged player first, and writes their tracking IDs into
// the frame, where the system's frame has room for them: as on the console,
// past the end of a frame of a title's own size. The same choice as
// davicarlos's ChoosePlayers for Kixenia
// (https://github.com/davicarlos/kixenia,
// src/xenia/kernel/xam/xam_nui_hud.cc, BSD-3), checked against the console's
// code. The Kinect ID setup's wave screen runs its wave detector for each
// tracked player this counts. Returns how many are tracked.
static uint32_t UpdatePlayerEngagement(uint8_t* frame, uint32_t engaged_id,
                                       X_NUI_PLAYER_ENGAGEMENT_UPDATE* out) {
  if (out) {
    std::memset(out, 0, sizeof(X_NUI_PLAYER_ENGAGEMENT_UPDATE));
    out->engaged_index = 0xFFFFFFFF;
    out->engaged_user_index = 0xFE;
    out->engaged_enrollment_index = 0xFFFFFFFE;
  }
  if (!frame) {
    return 0;
  }
  uint32_t chosen_ids[2] = {};
  float chosen_scores[2] = {FLT_MAX, FLT_MAX};
  uint32_t tracked_count = 0;
  bool anyone = false;
  for (uint32_t i = 0; i < kNuiSkeletonCount; ++i) {
    const uint8_t* skeleton = frame + kNuiFrameSkeletons + i * kNuiSkeletonSize;
    const uint32_t state = xe::load_and_swap<uint32_t>(skeleton);
    if (!state) {
      continue;
    }
    anyone = true;
    const uint32_t id = xe::load_and_swap<uint32_t>(skeleton + 4);
    if (state == kNuiSkeletonTracked) {
      // The block has room for two; a frame never has more tracked.
      if (out && tracked_count < 2) {
        out->tracked_indices[tracked_count] = i;
      }
      ++tracked_count;
    }
    float score;
    if (engaged_id && id == engaged_id) {
      if (out) {
        out->engaged_tracking_id = id;
        out->engaged_index = i;
        out->engaged_user_index = xe::load_and_swap<uint32_t>(skeleton + 0xC);
        out->engaged_enrollment_index =
            xe::load_and_swap<uint32_t>(skeleton + 8);
      }
      score = 0.0f;
    } else {
      // The distance across the floor: the position with its height left
      // out.
      const float x = xe::load_and_swap<float>(skeleton + 0x10);
      const float z = xe::load_and_swap<float>(skeleton + 0x18);
      score = std::sqrt(x * x + z * z);
      if (state == kNuiSkeletonTracked) {
        score -= 0.3f;
      }
      score = std::max(score, 0.1f);
    }
    uint32_t candidate = id;
    for (uint32_t n = 0; n < 2; ++n) {
      if (score < chosen_scores[n]) {
        std::swap(score, chosen_scores[n]);
        std::swap(candidate, chosen_ids[n]);
      }
    }
  }
  if (out) {
    out->tracked_count = std::min(tracked_count, 2u);
  }
  // With nobody in view the frame keeps what it held (xam 17559 0x8198B26C).
  if (anyone) {
    xe::store_and_swap<uint32_t>(frame + kNuiFrameChosenIds, chosen_ids[0]);
    xe::store_and_swap<uint32_t>(frame + kNuiFrameChosenIds + 4, chosen_ids[1]);
  }
  return tracked_count;
}

void xeXamNuiChoosePlayers(uint8_t* frame, uint32_t engaged_id) {
  UpdatePlayerEngagement(frame, engaged_id, nullptr);
}

// Ours: takes the throws out of the hands before the title that asks looks for
// them in its frame. Only the system's own Kinect screens ask, once for every
// new body: no game that was looked at has the call.
static void SteadyHands(uint8_t* frame) {
  static std::mutex mutex;
  static nui::FrameSteady steady;
  static uint32_t bodies = 0;
  static uint32_t put_back = 0;
  std::lock_guard<std::mutex> lock(mutex);
  put_back += steady.Steady(frame, Clock::QueryGuestUptimeMillis() / 1000.0);
  // Once a minute.
  if (++bodies == 1800) {
    XELOGI("Kinect: {} thrown hands put back in {} bodies", put_back, bodies);
    bodies = put_back = 0;
  }
}

void XamNuiPlayerEngagementUpdate_entry(
    lpvoid_t frame_ptr, dword_t engaged_tracking_id,
    pointer_t<X_NUI_PLAYER_ENGAGEMENT_UPDATE> out) {
  // Ours: after a button on a controller nobody has the hand until the next
  // wave. Told that its player isn't in the picture, the dashboard ends the
  // hand and looks for a wave (dash.xex 17559 0x92184108, 0x921820C8).
  const bool hands_away = kernel_state()->nui()->AreHandsAway();
  const uint32_t engaged_id = hands_away ? 0 : uint32_t(engaged_tracking_id);
  const uint32_t tracked_count =
      UpdatePlayerEngagement(frame_ptr.as<uint8_t*>(), engaged_id, out);
  if (!frame_ptr) {
    return;
  }
  if (tracked_count && cvars::allow_nui_initialization) {
    SteadyHands(frame_ptr.as<uint8_t*>());
  }
  // Ours, as a console has no box there. The dashboard looks for the hand in
  // this frame next, and would hold it over the tile behind the box, by now
  // "Close Tray". It drops a hand when neither the hand nor the wrist is seen
  // (dashnui 17559 0x9E788C68), and the player stays engaged. With the hands
  // away it holds none, and has to see a wave.
  if (kernel_state()->xam_state()->is_tray_box_present_ && !hands_away) {
    nui::NuiHud::HideHands(frame_ptr.as<uint8_t*>());
  }
  // Which step a system app's Kinect screen reached: a change in how many
  // players it is told are tracked, the first times.
  static uint32_t last_count = 0;
  static uint32_t changes_logged = 0;
  if (tracked_count != last_count && changes_logged < 32) {
    ++changes_logged;
    XELOGI("XamNuiPlayerEngagementUpdate: {} tracked (was {}), engaged {:X}",
           tracked_count, last_count, uint32_t(engaged_tracking_id));
  }
  last_count = tracked_count;
  // Whose hand the dashboard follows.
  static uint32_t last_engaged = 0;
  static uint32_t engaged_logged = 0;
  if (engaged_tracking_id != last_engaged && engaged_logged < 64) {
    ++engaged_logged;
    XELOGI("XamNuiPlayerEngagementUpdate: engaged {:X} (was {:X}){}",
           uint32_t(engaged_tracking_id), last_engaged,
           hands_away ? ", put away" : "");
  }
  last_engaged = engaged_tracking_id;
}
DECLARE_XAM_EXPORT1(XamNuiPlayerEngagementUpdate, kNone, kImplemented);

// The first of the two players XamNuiPlayerEngagementUpdate chose who is
// tracked in this frame, or -1 (xam 17559 0x8198B170, export 0x893).
qword_result_t XamNuiSkeletonGetBestSkeletonIndex_entry(lpvoid_t frame_ptr) {
  if (!frame_ptr) {
    return UINT64_MAX;
  }
  const uint8_t* frame = frame_ptr.as<uint8_t*>();
  for (uint32_t n = 0; n < 2; ++n) {
    const uint32_t id =
        xe::load_and_swap<uint32_t>(frame + kNuiFrameChosenIds + n * 4);
    if (!id) {
      continue;
    }
    for (uint32_t i = 0; i < kNuiSkeletonCount; ++i) {
      const uint8_t* skeleton =
          frame + kNuiFrameSkeletons + i * kNuiSkeletonSize;
      if (xe::load_and_swap<uint32_t>(skeleton + 4) != id) {
        continue;
      }
      if (xe::load_and_swap<uint32_t>(skeleton) == kNuiSkeletonTracked) {
        return i;
      }
      break;
    }
  }
  return UINT64_MAX;
}
DECLARE_XAM_EXPORT1(XamNuiSkeletonGetBestSkeletonIndex, kNone, kImplemented);

// How well one tracked player stands for a system Kinect screen, and what is
// in the way of it.
struct X_NUI_SKELETON_SCORE {
  xe::be<uint32_t> tracking_state;
  // The same, or position only (1) while anything below is in the way.
  xe::be<uint32_t> usable_state;
  xe::be<float> shoulders_missing;
  xe::be<uint32_t> upper_body_missing;
  // 1 at the picture's left edge to -1 at its right.
  xe::be<float> side_position;
  xe::be<uint32_t> near_side_edge;
  xe::be<float> distance;
  xe::be<uint32_t> too_close;
  // Between the shoulder line and the picture's width.
  xe::be<float> turn_degrees;
  // xam 17559 never sets this one.
  xe::be<uint32_t> turned_away;
  // 1 from the first time a hand of this player was tracked.
  xe::be<float> hand_seen;
  xe::be<uint32_t> no_hand_seen;
  xe::be<uint32_t> tracking_id;
  xe::be<uint32_t> skeleton_index;
  // They came into this place in this frame.
  xe::be<uint32_t> is_new;
};
static_assert_size(X_NUI_SKELETON_SCORE, 0x3C);

struct X_NUI_SKELETON_SCORES {
  X_NUI_SKELETON_SCORE players[2];
  xe::be<uint32_t> count;
};
static_assert_size(X_NUI_SKELETON_SCORES, 0x7C);

// xam 17559 0x8198B390.
static void ScoreSkeleton(const uint8_t* frame, uint32_t index,
                          X_NUI_SKELETON_SCORE& score) {
  constexpr uint32_t kShoulderCenter = 2, kHead = 3, kShoulderLeft = 4,
                     kHandLeft = 7, kShoulderRight = 8, kHandRight = 11;
  const uint8_t* skeleton =
      frame + kNuiFrameSkeletons + index * kNuiSkeletonSize;
  const auto value = [](const uint8_t* from) {
    return xe::load_and_swap<float>(from);
  };
  const auto joint_missing = [&](uint32_t joint) {
    return xe::load_and_swap<uint32_t>(skeleton + 0x160 + joint * 4) !=
           kNuiSkeletonTracked;
  };

  const uint32_t state = xe::load_and_swap<uint32_t>(skeleton);
  score.tracking_state = state;
  score.usable_state = state;
  if (state != kNuiSkeletonTracked) {
    return;
  }
  const uint32_t shoulders_missing =
      joint_missing(kShoulderLeft) + joint_missing(kShoulderRight);
  score.shoulders_missing = float(shoulders_missing);
  score.upper_body_missing = shoulders_missing == 2 && joint_missing(kHead);

  // The place across the 320 wide depth picture, in whole points (0x8198B0F0).
  const float x = value(skeleton + 0x10), z = value(skeleton + 0x18);
  const int32_t column =
      z == 0.0f ? 0
                : int32_t(std::clamp(x * 285.62961f / z + 160.0f, -1e6f, 1e6f));
  const float side_position = float(160 - column) * (1.0f / 160.0f);
  score.side_position = side_position;
  score.near_side_edge = std::fabs(side_position) >= 0.7f;
  score.distance = z;
  score.too_close = z <= 1.0f;

  // The shoulder line, taken from the half that is nearer to the sensor and
  // laid flat on the floor.
  const uint8_t* joints = skeleton + 0x20;
  const uint8_t* left = joints + kShoulderLeft * 0x10;
  const uint8_t* center = joints + kShoulderCenter * 0x10;
  const uint8_t* right = joints + kShoulderRight * 0x10;
  const bool left_nearer = value(right + 8) >= value(left + 8);
  const uint8_t* from = left_nearer ? left : center;
  const uint8_t* to = left_nearer ? center : right;
  const uint8_t* up = frame + 0x20;
  float line[3];
  float along_up = 0.0f;
  for (uint32_t i = 0; i < 3; ++i) {
    line[i] = value(to + i * 4) - value(from + i * 4);
    along_up += line[i] * value(up + i * 4);
  }
  float length_squared = 0.0f;
  for (uint32_t i = 0; i < 3; ++i) {
    line[i] -= along_up * value(up + i * 4);
    length_squared += line[i] * line[i];
  }
  const float across =
      length_squared > 0.0f ? line[0] / std::sqrt(length_squared) : 0.0f;
  score.turn_degrees = std::acos(std::clamp(across, -1.0f, 1.0f)) * 57.295776f;
  score.turned_away = 0;

  if (!joint_missing(kHandLeft) || !joint_missing(kHandRight)) {
    score.hand_seen = 1.0f;
  }
  score.no_hand_seen = float(score.hand_seen) == 0.0f;
  if (score.upper_body_missing || score.near_side_edge || score.too_close ||
      score.turned_away || score.no_hand_seen) {
    score.usable_state = 1;
  }
}

// Keeps the frame's tracked players in two places, each in their own from
// frame to frame, and scores them (xam 17559 0x8198B628, export 0x894). A
// system Kinect screen looks for its wave only in the players this counts:
// without it the dashboard sees a player and never gives them a hand. The
// layout was first worked out by davicarlos for Kixenia
// (https://github.com/davicarlos/kixenia,
// src/xenia/kernel/xam/xam_nui_hud.cc, BSD-3); read again in the console's
// code, which never calls a player turned away and remembers a hand it saw.
dword_result_t XamNuiSkeletonScoreUpdate_entry(
    lpvoid_t frame_ptr, pointer_t<X_NUI_SKELETON_SCORES> scores) {
  if (!frame_ptr || !scores) {
    return X_ERROR_SUCCESS;
  }
  const uint8_t* frame = frame_ptr.as<uint8_t*>();
  constexpr uint32_t kNone = UINT32_MAX;
  uint32_t place[2] = {kNone, kNone};
  uint32_t newcomers[2] = {kNone, kNone};
  uint32_t count = 0, new_count = 0;
  const auto id_of = [&](uint32_t index) {
    return xe::load_and_swap<uint32_t>(frame + kNuiFrameSkeletons +
                                       index * kNuiSkeletonSize + 4);
  };
  for (uint32_t i = 0; i < kNuiSkeletonCount && count < 2; ++i) {
    if (xe::load_and_swap<uint32_t>(frame + kNuiFrameSkeletons +
                                    i * kNuiSkeletonSize) !=
        kNuiSkeletonTracked) {
      continue;
    }
    const uint32_t id = id_of(i);
    if (scores->players[0].tracking_id == id) {
      place[0] = i;
    } else if (scores->players[1].tracking_id == id) {
      place[1] = i;
    } else {
      newcomers[new_count++] = i;
    }
    ++count;
  }
  // The second player is the only one left: they move to the first place.
  if (count == 1 && !new_count && place[0] == kNone) {
    scores->players[0] = scores->players[1];
    std::memset(&scores->players[1], 0, sizeof(X_NUI_SKELETON_SCORE));
    place[0] = place[1];
  }
  uint32_t next_newcomer = 0;
  for (uint32_t n = 0; n < count; ++n) {
    X_NUI_SKELETON_SCORE& score = scores->players[n];
    bool is_new = false;
    if (place[n] == kNone) {
      if (next_newcomer >= new_count) {
        break;
      }
      place[n] = newcomers[next_newcomer++];
      is_new = true;
    }
    const uint32_t id = id_of(place[n]);
    if (score.tracking_id && score.tracking_id != id) {
      std::memset(&score, 0, sizeof(score));
      is_new = true;
    }
    if (is_new) {
      score.hand_seen = 0.0f;
    }
    ScoreSkeleton(frame, place[n], score);
    score.tracking_id = id;
    score.skeleton_index = place[n];
    score.is_new = is_new;
  }
  scores->count = count;
  return X_ERROR_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamNuiSkeletonScoreUpdate, kNone, kImplemented);

}  // namespace xam
}  // namespace kernel
}  // namespace xe

DECLARE_XAM_EMPTY_REGISTER_EXPORTS(NUI);
