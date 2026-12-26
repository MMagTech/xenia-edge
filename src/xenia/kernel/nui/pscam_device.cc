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

#include "xenia/kernel/nui/pscam_device.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>
#include <thread>

#include "xenia/base/clock.h"
#include "xenia/base/cvar.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/base/memory.h"
#include "xenia/base/string.h"
#include "xenia/cpu/processor.h"
#include "xenia/emulator.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/nui/kinect_camera.h"
#include "xenia/kernel/nui/nui_data_store.h"
#include "xenia/kernel/xthread.h"

DECLARE_bool(log_kinect);
DECLARE_bool(kinect_color_exposure);
DECLARE_bool(kinect_mirror);

DEFINE_bool(kinect_color_matching, true,
            "Hand Kinect titles the color picture as the sensor sends it, with "
            "the sensor's own numbers for matching it to depth, as on the "
            "console. Off, or if the sensor doesn't give them, or with "
            "kinect_mirror, the picture is moved and enlarged by a fixed "
            "amount that fits people about 2 m away.",
            "Kernel");

DEFINE_bool(kinect_packed_depth, false,
            "Hand Kinect titles depth as the sensor sends it, 11 bits a pixel "
            "packed. Off, it's unpacked to 16 bits, the titles' main format.",
            "Kernel");

DEFINE_bool(kinect_full_detail_window, true,
            "When a title turns on the color window, which its Kinect ID keeps "
            "on a player's face and the calibration card on the card, have the "
            "Kinect send that part of its picture at full detail, at 30 frames "
            "a second. Off, the window is made by enlarging the whole picture "
            "at half the detail. Needs kinect_color_exposure; not while "
            "recording (kinect_record_path).",
            "Kernel");

DEFINE_path(kinect_record_path, "",
            "Record what the Kinect streams to Kinect titles to this file, for "
            "kinect_playback_path. About 22 MB a second.",
            "Kernel");

DEFINE_bool(kinect_test_record_motor, false,
            "For tests only: kinect_record_path also records what the Kinect's "
            "motor and accelerometer read with each depth frame, and playing "
            "the recording gives titles those readings back. Without them, a "
            "title that aims the sensor at the floor sees a floor that doesn't "
            "fit the angle. Builds without this setting can't play such "
            "recordings.",
            "Kernel");

DEFINE_bool(kinect_synthetic_depth, false,
            "Without a Kinect, stream empty depth frames to Kinect titles, for "
            "testing.",
            "Kernel");

namespace xe {
namespace kernel {
namespace nui {

namespace {
// The frame buffer request (code 0x05) a title queues.
struct X_PSCAM_FRAME_REQUEST {
  xe::be<uint32_t> code;
  xe::be<uint32_t> unknown_04[3];
  xe::be<uint32_t> context;             // 0x10, the title's
  xe::be<uint32_t> completion_routine;  // 0x14
  xe::be<uint32_t> stream;              // 0x18
  xe::be<uint32_t> buffer_ptr;          // 0x1C
  xe::be<uint32_t> buffer_size;         // 0x20
  xe::be<uint32_t> unknown_24;
  xe::be<uint32_t> result_ptr;  // 0x28, the request's +0x40
  // For color, the generation of the color settings the frame was taken
  // with (see kColorSettingsGenerationOffset).
  uint8_t color_settings_generation;  // 0x2C
  uint8_t unknown_2d[19];
  // The frame's sequence number and timestamp, which become the skeleton
  // frame's dwFrameNumber and liTimeStamp: a timestamp that never changes
  // leaves everything timed from frame to frame, such as a hand's speed, at
  // nothing.
  xe::be<uint32_t> sequence;  // 0x40
  xe::be<uint32_t> unknown_44;
  xe::be<uint64_t> timestamp_ms;  // 0x48
};
static_assert_size(X_PSCAM_FRAME_REQUEST, 0x50);
// The completion routine a request names, at +0x14 in every request.
constexpr uint32_t kRequestCompletionOffset = 0x14;
// Color settings (0x23) completed get a generation, a byte counter, at +0x18,
// and color frames carry the generation in effect when they were taken. A
// title's NUI runtime applies new settings, such as the window its identity
// runtime pans onto a face, from the first frame of their generation, and
// Kinect Sports (4D5308C9) uses no color until that frame comes.
constexpr uint32_t kRequestSetColorSettings = 0x23;
constexpr uint32_t kColorSettingsGenerationOffset = 0x18;
// The streams frame buffers are queued for.
constexpr uint32_t kStreamColor = 2;
constexpr uint32_t kStreamDepth = 4;
constexpr auto kFrameInterval = std::chrono::microseconds(33333);
constexpr X_STATUS kStatusDeviceNotConnected = X_STATUS(0xC000009D);

// The Kinect's color camera sits beside its depth camera and sees a wider
// field. A title finds the color pixel showing what a depth pixel does with
// what the sensor's calibration says of it, and gets color as the sensor sees
// it, as on the console (see xboxkrnl_usbcam.cc). Where that isn't known, such
// as with older recordings, a title takes the two to match pixel for pixel. So
// color is handed over registered to depth, each pixel what the color camera
// saw at the depth pixel in its place: color = kColorScale * (depth - center)
// + center + kColorOffset, as measured on a Kinect for Xbox 360 by matching
// the edges in its depth to the edges in its color, of people about 2 m away.
// Nearer things are a few pixels further over in color, its camera being
// 2.5 cm to the side.
constexpr float kColorScale = 0.915f;
constexpr float kColorOffsetX = -12.5f;
constexpr float kColorOffsetY = 26.5f;

// Where the color camera's picture at full detail has what the one at half the
// detail has at 0, as measured on a Kinect for Xbox 360 by matching the two:
// half a pixel over as its pixels are half the size, and 2 more to the right.
constexpr float kFullDetailOffsetX = 2.5f;
constexpr float kFullDetailOffsetY = 0.5f;

constexpr int kColorWidth = int(KinectCamera::kColorWidth);
constexpr int kColorHeight = int(KinectCamera::kColorHeight);

// Where the color camera saw what column or row i of a title's color stands
// for, in its picture at half the detail, or at full detail. With the window
// on, a title's color is the quarter of the picture around the window's
// center at twice the size, the window's x and y being in full detail pixels
// from the picture's center.
float ColorFrameSource(const PsCamDevice::ColorSettings& settings,
                       bool registered, bool full_detail, bool row, float i) {
  const float size = float(row ? kColorHeight : kColorWidth);
  const float center = (size - 1.0f) * 0.5f;
  // The depth pixel the color pixel is for.
  const float depth =
      settings.window
          ? size * 0.25f +
                (row ? settings.window_y : settings.window_x) * 0.5f +
                (i + 0.5f) * 0.5f - 0.5f
          : i;
  const float color = registered ? depth
                                 : kColorScale * (depth - center) + center +
                                       (row ? kColorOffsetY : kColorOffsetX);
  return full_detail
             ? color * 2.0f + (row ? kFullDetailOffsetY : kFullDetailOffsetX)
             : color;
}

// Where the settings' window starts in the camera's picture at full detail, of
// color handed over as the sensor sees it.
int32_t UntouchedWindowStart(const PsCamDevice::ColorSettings& settings,
                             bool row) {
  return int32_t(
      std::lround(ColorFrameSource(settings, true, true, row, 0.0f)));
}

// The part of the camera's picture at full detail with the settings' window
// in its middle, or, untouched, that is the window.
KinectCamera::ColorView FullDetailView(
    const PsCamDevice::ColorSettings& settings, bool registered,
    bool untouched) {
  KinectCamera::ColorView view;
  view.full_detail = true;
  if (untouched) {
    view.x = UntouchedWindowStart(settings, false);
    view.y = UntouchedWindowStart(settings, true);
  } else {
    view.x = int32_t(ColorFrameSource(settings, registered, true, false,
                                      (kColorWidth - 1) * 0.5f)) -
             kColorWidth / 2;
    view.y = int32_t(ColorFrameSource(settings, registered, true, true,
                                      (kColorHeight - 1) * 0.5f)) -
             kColorHeight / 2;
  }
  view.x = std::clamp(view.x, 0, KinectCamera::kMaxColorViewX) & ~1;
  view.y = std::clamp(view.y, 0, KinectCamera::kMaxColorViewY) & ~1;
  return view;
}

// Whether a full detail view has all of the settings' window. Unregistered,
// it's a little larger than the window, so the window can move some with the
// view staying where it is. Untouched, the view is the window, to within the
// two pixels the mosaic lets it move by.
bool HasWindow(const KinectCamera::ColorView& view,
               const PsCamDevice::ColorSettings& settings, bool registered,
               bool untouched) {
  if (untouched) {
    constexpr int32_t kNearest = 2;
    return view.full_detail && settings.window &&
           std::abs(view.x - UntouchedWindowStart(settings, false)) <=
               kNearest &&
           std::abs(view.y - UntouchedWindowStart(settings, true)) <= kNearest;
  }
  // The pixels of the same color either side are needed too.
  constexpr float kMargin = 2.0f;
  auto has = [&](bool row, int size, int32_t start) {
    return ColorFrameSource(settings, registered, true, row, 0.0f) >=
               float(start) + kMargin &&
           ColorFrameSource(settings, registered, true, row, float(size - 1)) <=
               float(start + size - 1) - kMargin;
  };
  return view.full_detail && settings.window &&
         has(false, kColorWidth, view.x) && has(true, kColorHeight, view.y);
}

// What a camera whose exposure can't be set is taken to expose with by itself:
// about what a Kinect's does in a living room. What a title asks for beyond
// that is made up for in the picture.
constexpr float kNominalExposureMs = 25.0f;
constexpr float kNominalGain = 8.0f;

// Makes the sensor's 8-bit Bayer (GRBG) color frame, showing view, the one a
// title is handed, the same format: registered to depth (unless it is
// already), with the window on the part of it around the window's center,
// and multiplied by the gains. Untouched, only the gains, unless the window is
// to be made from the whole picture.
void ViewColorFrame(const uint8_t* in, const KinectCamera::ColorView& view,
                    const PsCamDevice::ColorSettings& settings,
                    const float gains[3], bool registered, bool untouched,
                    uint8_t* out) {
  constexpr int kWidth = int(KinectCamera::kColorWidth);
  constexpr int kHeight = int(KinectCamera::kColorHeight);
  if (untouched && (view.full_detail || !settings.window)) {
    uint8_t levels[3][256];
    for (int color = 0; color < 3; ++color) {
      for (int i = 0; i < 256; ++i) {
        levels[color][i] =
            uint8_t(std::min(float(i) * gains[color] + 0.5f, 255.0f));
      }
    }
    for (int y = 0; y < kHeight; ++y) {
      // Red on even rows, blue on odd ones, and green.
      const uint8_t* even = levels[y & 1 ? 2 : 1];
      const uint8_t* odd = levels[y & 1 ? 1 : 0];
      for (int x = 0; x < kWidth; x += 2, in += 2, out += 2) {
        out[0] = even[in[0]];
        out[1] = odd[in[1]];
      }
    }
    return;
  }
  // The two pixels either side of where an output column or row comes from,
  // in one of the mosaic's two phases (a color's pixels are every other
  // one), and how far it is between them.
  struct Tap {
    int32_t i0, i1;
    float weight;
  };
  auto taps = [&](int size, bool row, std::vector<Tap>& phase0,
                  std::vector<Tap>& phase1) {
    phase0.resize(size);
    phase1.resize(size);
    for (int i = 0; i < size; ++i) {
      // Where the color camera saw what the output pixel stands for, in the
      // frame.
      const float color = ColorFrameSource(settings, registered,
                                           view.full_detail, row, float(i)) -
                          float(row ? view.y : view.x);
      for (int phase = 0; phase < 2; ++phase) {
        const int count = size / 2;
        const float f = (color - phase) * 0.5f;
        int k0 = int(std::floor(f));
        float weight = f - k0;
        if (k0 < 0) {
          k0 = 0;
          weight = 0.0f;
        } else if (k0 >= count - 1) {
          k0 = count - 1;
          weight = 0.0f;
        }
        const int k1 = std::min(k0 + 1, count - 1);
        (phase ? phase1 : phase0)[i] = {phase + 2 * k0, phase + 2 * k1, weight};
      }
    }
  };
  std::vector<Tap> columns[2], rows[2];
  taps(kWidth, false, columns[0], columns[1]);
  taps(kHeight, true, rows[0], rows[1]);
  auto sample = [&](int column_phase, int row_phase, int x, int y) {
    const Tap& column = columns[column_phase][x];
    const Tap& row = rows[row_phase][y];
    const uint8_t* row0 = in + row.i0 * kWidth;
    const uint8_t* row1 = in + row.i1 * kWidth;
    const float top =
        row0[column.i0] + (row0[column.i1] - row0[column.i0]) * column.weight;
    const float bottom =
        row1[column.i0] + (row1[column.i1] - row1[column.i0]) * column.weight;
    return top + (bottom - top) * row.weight;
  };
  for (int y = 0; y < kHeight; ++y) {
    for (int x = 0; x < kWidth; ++x) {
      float value;
      if ((x ^ y) & 1) {
        // Red on even rows, blue on odd ones.
        value = y & 1 ? sample(0, 1, x, y) * gains[2]
                      : sample(1, 0, x, y) * gains[0];
      } else {
        value = (sample(0, 0, x, y) + sample(1, 1, x, y)) * 0.5f * gains[1];
      }
      out[y * kWidth + x] = uint8_t(std::min(value + 0.5f, 255.0f));
    }
  }
}
}  // namespace

PsCamDevice::PsCamDevice(KernelState* kernel_state)
    : kernel_state_(kernel_state) {}

PsCamDevice::~PsCamDevice() { Shutdown(); }

bool PsCamDevice::IsAvailable() {
  std::lock_guard<std::mutex> lock(mutex_);
  OpenCamera();
  return camera_ || synthetic_;
}

void PsCamDevice::OpenCamera() {
  if (camera_opened_) {
    return;
  }
  camera_opened_ = true;
  camera_ = KinectCamera::Open(kernel_state_->emulator()->storage_root());
  needs_simulated_motor_ = camera_ && camera_->NeedsSimulatedMotor();
  synthetic_ = !camera_ && cvars::kinect_synthetic_depth;
  if (synthetic_) {
    XELOGI("Kinect: no Kinect, streaming empty depth frames instead");
  }
  // As xam does at every sensor start (0x817FCA90): the stored card pair, if
  // any, is put in force through 0x28.
  float stored[2];
  if ((camera_ || synthetic_) && GetStoredCardCalibration(stored)) {
    ApplyCardCalibrationLocked(stored[0], stored[1], "kept on this computer");
  }
}

namespace {
// The record xam keeps on the sensor: 16-bit 0x001A, then the 0x30 bytes the
// card program hands over, of which only the pair (two big-endian floats)
// survives. Here it's a file of the NUI data store, with 0x1A as its version.
constexpr char kCardCalibrationKey[] = "depth_calibration";
constexpr uint64_t kCardCalibrationVersion = 0x1A;
constexpr size_t kCardCalibrationSize = 0x30;
}  // namespace

bool PsCamDevice::GetStoredCardCalibration(float pair[2]) {
  uint64_t version;
  std::vector<uint8_t> data;
  if (!kernel_state_->nui_data_store()->Read(nui::NuiDataStore::Kind::kSystem,
                                             kCardCalibrationKey, version,
                                             data) ||
      version != kCardCalibrationVersion || data.size() < 8) {
    return false;
  }
  pair[0] = xe::load_and_swap<float>(data.data());
  pair[1] = xe::load_and_swap<float>(data.data() + 4);
  return true;
}

bool PsCamDevice::StoreCardCalibration(float scale, float offset) {
  std::lock_guard<std::mutex> lock(mutex_);
  OpenCamera();
  if (!camera_ && !synthetic_) {
    return false;
  }
  std::vector<uint8_t> data(kCardCalibrationSize, 0);
  xe::store_and_swap<float>(data.data(), scale);
  xe::store_and_swap<float>(data.data() + 4, offset);
  if (!kernel_state_->nui_data_store()->Write(
          nui::NuiDataStore::Kind::kSystem, kCardCalibrationKey,
          kCardCalibrationVersion, data.data(), data.size())) {
    return false;
  }
  XELOGI(
      "Kinect: calibration card pair {:.4f} and {:.1f} mm kept on this "
      "computer, not on the sensor",
      scale, offset);
  ApplyCardCalibrationLocked(scale, offset, "kept on this computer");
  return true;
}

bool PsCamDevice::IsColorUntouched() const {
  const KinectCalibration* calibration =
      camera_ ? camera_->GetCalibration() : nullptr;
  return cvars::kinect_color_matching && !cvars::kinect_mirror && calibration &&
         calibration->HasColorMatching() && !camera_->IsColorRegistered();
}

bool PsCamDevice::GetColorMatching(KinectCalibration& calibration) {
  std::lock_guard<std::mutex> lock(mutex_);
  OpenCamera();
  if (!IsColorUntouched()) {
    return false;
  }
  calibration = *camera_->GetCalibration();
  return true;
}

bool PsCamDevice::GetDepthTable(uint16_t* table) {
  std::lock_guard<std::mutex> lock(mutex_);
  OpenCamera();
  const KinectCalibration* calibration =
      camera_ ? camera_->GetCalibration() : nullptr;
  if (calibration && card_pair_applied_) {
    KinectCalibration applied = *calibration;
    applied.field_scale = applied_card_pair_[0];
    applied.field_offset = applied_card_pair_[1];
    MakeKinectDepthTable(&applied, table);
  } else {
    MakeKinectDepthTable(calibration, table);
  }
  return calibration != nullptr;
}

bool PsCamDevice::GetCardCalibration(float pair[2]) {
  std::lock_guard<std::mutex> lock(mutex_);
  OpenCamera();
  if (!camera_ && !synthetic_) {
    return false;
  }
  if (card_pair_applied_) {
    pair[0] = applied_card_pair_[0];
    pair[1] = applied_card_pair_[1];
    return true;
  }
  const KinectCalibration* calibration =
      camera_ ? camera_->GetCalibration() : nullptr;
  pair[0] = calibration ? calibration->field_scale : 1.0f;
  pair[1] = calibration ? calibration->field_offset : 0.0f;
  return true;
}

bool PsCamDevice::ApplyCardCalibration(float scale, float offset) {
  std::lock_guard<std::mutex> lock(mutex_);
  OpenCamera();
  if (!camera_ && !synthetic_) {
    return false;
  }
  ApplyCardCalibrationLocked(scale, offset, "not stored");
  return true;
}

void PsCamDevice::ApplyCardCalibrationLocked(float scale, float offset,
                                             const char* source) {
  if (!(scale >= 0.5f && scale <= 1.5f) || !std::isfinite(offset)) {
    scale = 1.0f;
    offset = 0.0f;
  }
  card_pair_applied_ = true;
  applied_card_pair_[0] = scale;
  applied_card_pair_[1] = offset;
  XELOGI("Kinect: calibration card pair {:.4f} and {:.1f} mm in force, {}",
         scale, offset, source);
}

bool PsCamDevice::GetLensNumbers(float numbers[4]) {
  std::lock_guard<std::mutex> lock(mutex_);
  OpenCamera();
  if (!camera_ && !synthetic_) {
    return false;
  }
  // The console's camera driver answers from a fixed table of its own, the
  // same for every sensor, not from the sensor (found by davicarlos for
  // Kixenia, https://github.com/davicarlos/kixenia); its values aren't known.
  // The Kinect calibration card finds the card in the 640x480 color picture
  // with them, and it measures with the color window on (0x23): the middle
  // 640x480 of the sensor's full 1280x960 picture, not all of it at half the
  // resolution. So the color camera's own would be its published nominal focal
  // length, 531.15 pixels at 640x480, doubled. Where titles aren't handed the
  // color camera's picture, it's enlarged to lie on depth's (kColorScale), and
  // the focal length grows with it. Without that the card seems 9% nearer than
  // it is, and the program saves a correction that pulls all of depth nearer.
  constexpr float kFocalLength = 531.15f * 2.0f;
  numbers[0] = numbers[1] =
      IsColorUntouched() ? kFocalLength : kFocalLength / kColorScale;
  numbers[2] = 320.0f;
  numbers[3] = 240.0f;
  return true;
}

X_STATUS PsCamDevice::QueueFrameBuffer(uint32_t request_address) {
  std::lock_guard<std::mutex> lock(mutex_);
  OpenCamera();
  if (!camera_ && !synthetic_) {
    return kStatusDeviceNotConnected;
  }
  if (stopping_) {
    return X_STATUS_UNSUCCESSFUL;
  }
  StartStreaming();
  auto* request =
      kernel_state_->memory()->TranslateVirtual<X_PSCAM_FRAME_REQUEST*>(
          request_address);
  switch (request->stream) {
    case kStreamDepth:
      depth_buffers_.push_back(request_address);
      LogKinectTiming("queue", double(depth_buffers_.size()));
      break;
    case kStreamColor:
      color_buffers_.push_back(request_address);
      break;
    default:
      XELOGW("Kinect: frame buffer for unknown stream {}",
             uint32_t(request->stream));
      return X_STATUS_INVALID_PARAMETER;
  }
  frame_or_buffer_.notify_all();
  return X_STATUS_PENDING;
}

X_STATUS PsCamDevice::QueueAsyncCompletion(uint32_t request_address) {
  const uint32_t completion =
      xe::load_and_swap<uint32_t>(kernel_state_->memory()->TranslateVirtual(
          request_address + kRequestCompletionOffset));
  std::lock_guard<std::mutex> lock(mutex_);
  if (!completion) {
    color_settings_ = next_color_settings_;
    return X_STATUS_SUCCESS;
  }
  if (stopping_) {
    return X_STATUS_UNSUCCESSFUL;
  }
  StartWorker();
  async_requests_.push_back(request_address);
  frame_or_buffer_.notify_all();
  return X_STATUS_PENDING;
}

void PsCamDevice::SetColorSettings(const ColorSettings& settings) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (cvars::log_kinect && settings.window != next_color_settings_.window) {
    XELOGI("Kinect: color window {}, at {}, {}", settings.window ? "on" : "off",
           settings.window_x, settings.window_y);
  }
  next_color_settings_ = settings;
  if (!settings.window) {
    next_color_settings_.window_x = 0;
    next_color_settings_.window_y = 0;
  }
  UpdateColorView();
  if (!cvars::kinect_color_exposure) {
    // The camera exposes by itself, and the gains multiply its pictures from
    // the request on.
    color_settings_ = next_color_settings_;
    return;
  }
  ApplyColorExposure();
}

void PsCamDevice::UpdateColorView() {
  if (!real_color_ || !camera_->HasColorViews()) {
    return;
  }
  const ColorSettings& settings = next_color_settings_;
  const bool registered = camera_->IsColorRegistered();
  const bool untouched = IsColorUntouched();
  KinectCamera::ColorView view;
  // A recording is of the whole picture.
  if (settings.window && cvars::kinect_full_detail_window && !recorder_) {
    // Each move costs a frame, so only when the window leaves the view.
    view = HasWindow(color_view_, settings, registered, untouched)
               ? color_view_
               : FullDetailView(settings, registered, untouched);
    if (!HasWindow(view, settings, registered, untouched)) {
      // Further out than the camera sees at full detail.
      view = {};
    }
  }
  if (view != color_view_) {
    color_view_ = view;
    camera_->SetColorView(view);
  }
}

bool PsCamDevice::ColorFrameHasSettings() const {
  if (color_frame_view_.full_detail) {
    return HasWindow(color_frame_view_, color_settings_,
                     camera_->IsColorRegistered(), IsColorUntouched());
  }
  // The window can be made from the whole picture, but not while the sharper
  // one is on its way.
  return !color_settings_.window || !color_view_.full_detail ||
         !camera_->HasColorViews();
}

void PsCamDevice::ApplyColorExposure() {
  if (!camera_ || !cvars::kinect_color_exposure) {
    return;
  }
  const ColorSettings& settings = next_color_settings_;
  KinectCamera::ColorExposure exposure;
  exposure.time_ms = settings.exposure_ms;
  std::copy_n(settings.gains, 3, exposure.gains);
  camera_->SetColorExposure(settings.manual_exposure ? &exposure : nullptr);
  camera_->SetColorMetering(settings.metering);
}

bool PsCamDevice::GetColorMetering(float window[4]) {
  std::lock_guard<std::mutex> lock(mutex_);
  return cvars::kinect_color_exposure && camera_ &&
         camera_->GetColorMetering(window);
}

void PsCamDevice::GetColorExposure(float& exposure_ms, float gains[3]) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!cvars::kinect_color_exposure) {
    // Not the camera's: 1 for each, which titles take as some exposure.
    exposure_ms = 1.0f;
    std::fill_n(gains, 3, 1.0f);
    return;
  }
  KinectCamera::ColorExposure exposure;
  if (!camera_ || !camera_->GetColorExposure(exposure)) {
    const ColorSettings& settings = next_color_settings_;
    exposure.time_ms =
        settings.exposure_ms > 0.0f ? settings.exposure_ms : kNominalExposureMs;
    const float green =
        settings.gains[1] > 0.0f ? settings.gains[1] : kNominalGain;
    for (int i = 0; i < 3; ++i) {
      exposure.gains[i] = settings.gains[i] > 0.0f ? settings.gains[i] : green;
    }
  }
  exposure_ms = exposure.time_ms;
  std::copy_n(exposure.gains, 3, gains);
}

bool PsCamDevice::HasChipExposure() {
  std::lock_guard<std::mutex> lock(mutex_);
  KinectCamera::ColorExposure exposure;
  return cvars::kinect_color_exposure && camera_ &&
         camera_->GetColorExposure(exposure);
}

void PsCamDevice::StartWorker() {
  if (worker_) {
    return;
  }
  worker_running_ = true;
  worker_ = object_ref<XHostThread>(new XHostThread(
      kernel_state_, 64 * 1024, 0,
      [this]() {
        WorkerMain();
        return 0;
      },
      kernel_state_->GetSystemProcess()));
  worker_->set_name("Kinect Camera");
  worker_->Create();
}

void PsCamDevice::StartStreaming() {
  if (streaming_) {
    return;
  }
  streaming_ = true;
  frame_.assign(KinectCamera::kDepthFrameBytes, 0xFF);
  if (camera_ && !cvars::kinect_record_path.empty()) {
    recorder_ = std::make_unique<KinectRecorder>(cvars::kinect_record_path);
    camera_->SetRecorder(recorder_.get());
    if (const KinectCalibration* calibration = camera_->GetCalibration()) {
      recorder_->AddFrame(KinectRecorder::Stream::kCalibration,
                          reinterpret_cast<const uint8_t*>(calibration),
                          sizeof(*calibration));
    }
  }
  if (camera_ &&
      !camera_->Start([this](const uint8_t* data, size_t size,
                             uint32_t) { OnDepthFrame(data, size); },
                      [this](const uint8_t* data, size_t size, uint32_t) {
                        OnColorFrame(data, size);
                      })) {
    camera_.reset();
    synthetic_ = cvars::kinect_synthetic_depth;
  }
  real_color_ = camera_ && camera_->IsColorStreaming();
  color_view_ = color_frame_view_ = {};
  ApplyColorExposure();
  UpdateColorView();
  if (camera_) {
    if (KinectMotor* motor = kernel_state_->kinect_motor()) {
      motor->SetLed(KinectMotor::Led::kGreen);
    }
  }
  StartWorker();
}

void PsCamDevice::OnDepthFrame(const uint8_t* data, size_t size) {
  LogKinectTiming("sensor");
  if (recorder_) {
    if (cvars::kinect_test_record_motor) {
      KinectMotor::State state;
      KinectMotor* motor = kernel_state_->kinect_motor();
      if (motor && motor->GetState(state)) {
        recorder_->AddFrame(KinectRecorder::Stream::kMotorState,
                            reinterpret_cast<const uint8_t*>(&state),
                            sizeof(state));
      }
    }
    recorder_->AddFrame(KinectRecorder::Stream::kDepth, data, size);
  }
  std::lock_guard<std::mutex> lock(mutex_);
  std::memcpy(frame_.data(), data, std::min(size, frame_.size()));
  frame_ready_ = true;
  frame_time_ms_ = FrameTimeMs();
  frame_or_buffer_.notify_all();
  // A frame from the sensor every 10 seconds, to check what it sees.
  if (cvars::log_kinect && !(++frames_received_ % 300)) {
    const std::filesystem::path path =
        kernel_state_->emulator()->cache_root() /
        fmt::format("kinect_depth_frame_{:05}.raw", frames_received_);
    if (FILE* file = xe::filesystem::OpenFile(path, "wb")) {
      fwrite(frame_.data(), 1, frame_.size(), file);
      fclose(file);
      XELOGI("Kinect: saved a raw depth frame to {}",
             xe::strip_pii(xe::path_to_utf8(path)));
    }
  }
}

void PsCamDevice::OnColorFrame(const uint8_t* data, size_t size) {
  LogKinectTiming("color");
  if (recorder_) {
    recorder_->AddFrame(camera_->IsColorRegistered()
                            ? KinectRecorder::Stream::kRegisteredColor
                            : KinectRecorder::Stream::kColor,
                        data, size);
  }
  std::lock_guard<std::mutex> lock(mutex_);
  color_frame_.assign(data, data + size);
  color_frame_view_ = camera_->GetColorFrameView();
  color_frame_ready_ = true;
  color_frame_time_ms_ = FrameTimeMs();
  frame_or_buffer_.notify_all();
  if (cvars::log_kinect && !(++color_frames_received_ % 300)) {
    const std::filesystem::path path =
        kernel_state_->emulator()->cache_root() /
        fmt::format("kinect_color_frame_{:05}.raw", color_frames_received_);
    if (FILE* file = xe::filesystem::OpenFile(path, "wb")) {
      fwrite(color_frame_.data(), 1, color_frame_.size(), file);
      fclose(file);
      XELOGI("Kinect: saved a raw color frame to {}",
             xe::strip_pii(xe::path_to_utf8(path)));
    }
  }
}

uint64_t PsCamDevice::FrameTimeMs() {
  // The guest's uptime when the sensor delivered the frame, never 0.
  return std::max<uint64_t>(Clock::QueryGuestUptimeMillis(), 1);
}

void PsCamDevice::WorkerMain() {
  using clock = std::chrono::steady_clock;
  auto next_synthetic_depth = clock::now();
  // Without the sensor's color, a gray picture at its rate.
  auto next_color = clock::now();
  std::vector<uint8_t> depth;
  std::vector<uint16_t> raw_depth;
  std::vector<uint8_t> color;
  std::vector<uint8_t> sensor_color;
  // Color settings waiting for frames with their exposure, and since when.
  std::deque<uint32_t> settings_requests;
  auto settings_since = clock::now();
  constexpr auto kLongestSettingsWait = std::chrono::milliseconds(200);
  // For the log, with the sensor's color: when color was last handed over,
  // since when a buffer has waited for the next frame, how many frames from
  // the sensor were left out meanwhile for not fitting the settings, and how
  // many waits were long. A title's identity runtime gives a player up when
  // the color frames of a face picture take it more than a second
  // (docs/kinect-console.md), and says nothing. So a wait that has lasted
  // this long gets a line, with how many frames were left out here (frames
  // the camera itself left out or got damaged are not in that count), and
  // another when it ends: the first twenty waits, then every hundredth.
  // Numbers only, nothing of the picture.
  constexpr auto kLongColorWait = std::chrono::milliseconds(500);
  auto color_handed_time = clock::now();
  auto color_waiting_since = color_handed_time;
  bool color_waiting = false;
  bool color_wait_long = false;
  uint32_t color_long_waits = 0;
  uint32_t color_frames_unfit = 0;
  auto view_text = [](const KinectCamera::ColorView& view) {
    return view.full_detail
               ? fmt::format("{}, {} at full detail", view.x, view.y)
               : std::string("whole");
  };
  while (true) {
    uint32_t depth_request = 0;
    uint32_t depth_number = 0;
    uint64_t depth_time_ms = 0;
    uint32_t color_request = 0;
    uint32_t color_number = 0;
    uint64_t color_time_ms = 0;
    bool view_color = false;
    bool color_registered = false;
    bool color_untouched = false;
    KinectCamera::ColorView color_view;
    ColorSettings color_settings;
    float color_gains[3] = {1.0f, 1.0f, 1.0f};
    std::deque<uint32_t> async_requests;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      frame_or_buffer_.wait_for(lock, std::chrono::milliseconds(5), [&]() {
        return stopping_ || !async_requests_.empty() ||
               (frame_ready_ && !depth_buffers_.empty()) ||
               (color_frame_ready_ && !color_buffers_.empty());
      });
      if (stopping_) {
        break;
      }
      const auto now = clock::now();
      if (!cvars::kinect_color_exposure) {
        async_requests.swap(async_requests_);
      }
      for (uint32_t async_request : async_requests_) {
        if (xe::load_and_swap<uint32_t>(
                kernel_state_->memory()->TranslateVirtual(async_request)) ==
            kRequestSetColorSettings) {
          settings_requests.push_back(async_request);
          settings_since = now;
        } else {
          async_requests.push_back(async_request);
        }
      }
      async_requests_.clear();
      if (!settings_requests.empty() &&
          (!camera_ ||
           (!camera_->IsColorExposurePending() &&
            !camera_->IsColorViewPending()) ||
           now - settings_since > kLongestSettingsWait)) {
        async_requests.insert(async_requests.end(), settings_requests.begin(),
                              settings_requests.end());
        settings_requests.clear();
        color_settings_ = next_color_settings_;
      }
      if (synthetic_ && now >= next_synthetic_depth) {
        // An empty room: every pixel reads as no depth (all 11 bits set).
        next_synthetic_depth += kFrameInterval;
        frame_ready_ = true;
        frame_time_ms_ = FrameTimeMs();
      }
      if (frame_ready_ && !depth_buffers_.empty()) {
        depth_request = depth_buffers_.front();
        depth_buffers_.pop_front();
        depth_number = ++depth_frame_number_;
        depth_time_ms = frame_time_ms_;
        frame_ready_ = false;
        if (cvars::kinect_packed_depth) {
          depth = frame_;
        } else {
          // Big-endian 16-bit values.
          raw_depth.resize(KinectCamera::kDepthWidth *
                           KinectCamera::kDepthHeight);
          UnpackKinectDepth(frame_.data(), raw_depth.data());
          depth.resize(raw_depth.size() * 2);
          for (size_t i = 0; i < raw_depth.size(); ++i) {
            depth[i * 2] = uint8_t(raw_depth[i] >> 8);
            depth[i * 2 + 1] = uint8_t(raw_depth[i]);
          }
        }
      }
      if (real_color_ && color_frame_ready_ && !ColorFrameHasSettings()) {
        color_frame_ready_ = false;
        ++color_frames_unfit;
      }
      if (!color_buffers_.empty() &&
          (real_color_ ? color_frame_ready_ : now >= next_color)) {
        color_request = color_buffers_.front();
        color_buffers_.pop_front();
        color_number = ++color_frame_number_;
        auto* request =
            kernel_state_->memory()->TranslateVirtual<X_PSCAM_FRAME_REQUEST*>(
                color_request);
        if (real_color_) {
          color_frame_ready_ = false;
          sensor_color = color_frame_;
          color_time_ms = color_frame_time_ms_;
          view_color = sensor_color.size() == KinectCamera::kColorFrameBytes;
          if (!view_color) {
            color = sensor_color;
          }
          color_untouched = IsColorUntouched();
          color_registered =
              color_untouched || (camera_ && camera_->IsColorRegistered());
          color_view = color_frame_view_;
          color_settings = color_settings_;
          KinectCamera::ColorExposure exposure;
          if (!cvars::kinect_color_exposure) {
            std::copy_n(color_settings.gains, 3, color_gains);
          } else if (camera_ && camera_->GetColorExposure(exposure)) {
            std::fill_n(color_gains, 3, camera_->GetColorGainLeft());
          } else if (color_settings.manual_exposure) {
            const float time = color_settings.exposure_ms > 0.0f
                                   ? color_settings.exposure_ms
                                   : kNominalExposureMs;
            const float green = color_settings.gains[1] > 0.0f
                                    ? color_settings.gains[1]
                                    : kNominalGain;
            for (int i = 0; i < 3; ++i) {
              const float gain = color_settings.gains[i] > 0.0f
                                     ? color_settings.gains[i]
                                     : green;
              color_gains[i] =
                  time * gain / (kNominalExposureMs * kNominalGain);
            }
          }
        } else {
          next_color =
              std::max(next_color + kFrameInterval, now - kFrameInterval);
          color.assign(request->buffer_size, 0x80);
          color_time_ms = FrameTimeMs();
        }
      }
      if (real_color_) {
        const auto ms = [](clock::duration time) {
          return std::chrono::duration_cast<std::chrono::milliseconds>(time)
              .count();
        };
        // Whether the long wait under way gets its lines.
        const auto logged = [&]() {
          return color_long_waits <= 20 || !(color_long_waits % 100);
        };
        if (color_request) {
          if (color_wait_long && logged()) {
            XELOGI(
                "Kinect: color handed to the title after a wait of {} ms (long "
                "wait {} this session, {} ms since the frame before). Color "
                "window {}, view {}; {} sensor frames left out meanwhile",
                ms(now - color_waiting_since), color_long_waits,
                ms(now - color_handed_time),
                color_settings_.window ? "on" : "off",
                view_text(color_frame_view_), color_frames_unfit);
          }
          color_handed_time = now;
          color_waiting = color_wait_long = false;
          color_frames_unfit = 0;
        }
        if (color_buffers_.empty()) {
          color_waiting = color_wait_long = false;
        } else if (!color_waiting) {
          color_waiting = true;
          color_waiting_since = now;
        } else if (!color_wait_long &&
                   now - color_waiting_since > kLongColorWait) {
          color_wait_long = true;
          ++color_long_waits;
          // With the window on or asked for, where frames can be left out.
          if (logged() &&
              (color_settings_.window || next_color_settings_.window)) {
            KinectCamera::ColorExposure exposure;
            const bool has_exposure =
                camera_ && camera_->GetColorExposure(exposure);
            XELOGI(
                "Kinect: a color buffer has waited {} ms for a frame (long "
                "wait {} this session; {} waiting, {} ms since the last frame "
                "handed over, {} sensor frames left out since). Color window "
                "{} in force and {} asked; view asked {}, the last frame's {}; "
                "the camera's view {} and exposure {}, {:.1f} ms; {} settings "
                "requests held",
                ms(now - color_waiting_since), color_long_waits,
                color_buffers_.size(), ms(now - color_handed_time),
                color_frames_unfit, color_settings_.window ? "on" : "off",
                next_color_settings_.window ? "on" : "off",
                view_text(color_view_), view_text(color_frame_view_),
                camera_ && camera_->IsColorViewPending() ? "on its way"
                                                         : "shown",
                camera_ && camera_->IsColorExposurePending() ? "on its way"
                                                             : "in",
                has_exposure ? exposure.time_ms : 0.0f,
                settings_requests.size());
          }
        }
      }
    }
    for (uint32_t async_request : async_requests) {
      auto* words =
          kernel_state_->memory()->TranslateVirtual<xe::be<uint32_t>*>(
              async_request);
      if (words[0] == kRequestSetColorSettings) {
        words[kColorSettingsGenerationOffset / 4] =
            ++color_settings_generation_;
      }
      uint64_t args[] = {async_request, uint64_t(X_STATUS_SUCCESS), 0};
      kernel_state_->processor()->Execute(
          worker_->thread_state(),
          xe::load_and_swap<uint32_t>(kernel_state_->memory()->TranslateVirtual(
              async_request + kRequestCompletionOffset)),
          args, xe::countof(args));
    }
    if (depth_request) {
      LogKinectTiming("deliver", double(depth_number));
      CompleteFrameBuffer(depth_request, depth.data(), uint32_t(depth.size()),
                          depth_number, depth_time_ms);
    }
    if (color_request) {
      if (view_color) {
        color.resize(sensor_color.size());
        ViewColorFrame(sensor_color.data(), color_view, color_settings,
                       color_gains, color_registered, color_untouched,
                       color.data());
        // A frame as handed over every 10 seconds, beside the sensor's.
        if (cvars::log_kinect && !(color_number % 300)) {
          const std::filesystem::path path =
              kernel_state_->emulator()->cache_root() /
              fmt::format("kinect_color_view_{:05}{}.raw", color_number,
                          color_view.full_detail  ? "_window_full"
                          : color_settings.window ? "_window"
                                                  : "");
          if (FILE* file = xe::filesystem::OpenFile(path, "wb")) {
            fwrite(color.data(), 1, color.size(), file);
            fclose(file);
          }
        }
      }
      kernel_state_->memory()
          ->TranslateVirtual<X_PSCAM_FRAME_REQUEST*>(color_request)
          ->color_settings_generation = color_settings_generation_;
      CompleteFrameBuffer(color_request, color.data(), uint32_t(color.size()),
                          color_number, color_time_ms);
    }
  }
  worker_running_ = false;
}

void PsCamDevice::CompleteFrameBuffer(uint32_t request_address,
                                      const uint8_t* data, uint32_t size,
                                      uint32_t frame_number,
                                      uint64_t timestamp_ms) {
  auto* request =
      kernel_state_->memory()->TranslateVirtual<X_PSCAM_FRAME_REQUEST*>(
          request_address);
  const bool filled = request->buffer_ptr && request->buffer_size >= size;
  if (filled) {
    std::memcpy(kernel_state_->memory()->TranslateVirtual(request->buffer_ptr),
                data, size);
  }
  request->sequence = frame_number;
  request->timestamp_ms = timestamp_ms;
  const uint32_t routine = request->completion_routine;
  if (!routine) {
    return;
  }
  uint64_t args[] = {
      request_address,
      filled ? uint64_t(X_STATUS_SUCCESS) : uint64_t(X_STATUS_BUFFER_TOO_SMALL),
      filled ? uint64_t(size) : 0};
  kernel_state_->processor()->Execute(worker_->thread_state(), routine, args,
                                      xe::countof(args));
}

void PsCamDevice::Shutdown() {
  LogKinectRequestSummary();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_ = true;
    frame_or_buffer_.notify_all();
  }
  for (int i = 0; i < 200 && worker_running_; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  if (camera_) {
    camera_->Stop();
    camera_.reset();
    // Dark, as with the console off.
    if (KinectMotor* motor = kernel_state_->kinect_motor()) {
      motor->SetLed(KinectMotor::Led::kOff);
    }
  }
  recorder_.reset();
}

}  // namespace nui
}  // namespace kernel
}  // namespace xe
