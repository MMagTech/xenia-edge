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

#ifndef XENIA_KERNEL_NUI_PSCAM_DEVICE_H_
#define XENIA_KERNEL_NUI_PSCAM_DEVICE_H_

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <vector>

#include "xenia/kernel/nui/kinect_camera.h"
#include "xenia/kernel/xobject.h"
#include "xenia/xbox.h"

namespace xe {
namespace kernel {

class KernelState;
class XHostThread;

namespace nui {


// How many of each request titles made of the sensor, and what each was
// answered with, as one info line (xboxkrnl_usbcam.cc).
void LogKinectRequestSummary();

// The console's Kinect camera driver as titles see it through
// PsCamDeviceRequest: frame buffers a title's NUI runtime queues are filled
// with depth from the host's Kinect and handed back through the completion
// routine each one names.
class PsCamDevice {
 public:
  explicit PsCamDevice(KernelState* kernel_state);
  ~PsCamDevice();

  // Whether there's a sensor to stream from, opening the host's Kinect the
  // first time.
  bool IsAvailable();
  // Whether the host's Kinect was looked for and wasn't there, without
  // looking for it.
  bool IsKnownMissing() {
    std::lock_guard<std::mutex> lock(mutex_);
    return camera_opened_ && !camera_ && !synthetic_;
  }
  // Whether frames are being streamed, from the first queued frame buffer.
  bool IsStreaming() {
    std::lock_guard<std::mutex> lock(mutex_);
    return streaming_;
  }
  // Whether the camera opened has no tilt motor of its own, so titles get a
  // simulated one. Without the lock: KernelState asks under its own.
  bool NeedsSimulatedMotor() const { return needs_simulated_motor_; }

  // What the sensor knows of itself (0x0D, 0x0E), if titles get its color as
  // it comes and match it to depth themselves (kinect_color_matching). False
  // if color is handed over registered to depth.
  bool GetColorMatching(KinectCalibration& calibration);
  // The millimeters each raw depth value stands for (0x18), and whether they
  // come from the sensor's calibration.
  bool GetDepthTable(uint16_t* table);
  // The Kinect calibration card's scale and offset the depth is worked out
  // with (0x2C), as the depth table uses them: what the card stored on the
  // sensor, else 1 and 0. False without a sensor.
  bool GetCardCalibration(float pair[2]);
  // Puts a calibration card pair in force without storing it (0x28): the
  // depth table and 0x2C use it from now on, until another is applied or the
  // emulator closes. Nothing is written to the sensor. As the console's
  // driver does, a scale outside 0.5 to 1.5 is taken as 1 and 0. False
  // without a sensor.
  bool ApplyCardCalibration(float scale, float offset);
  // Keeps a calibration card pair as the console's xam keeps it on the
  // sensor (XamNuiStoreDepthCalibration), but in a file on the computer, the
  // emulator's nui folder: nothing is written to the sensor. Then puts it in
  // force as 0x28 does, and again each time the sensor is opened. False
  // without a sensor or if the file can't be written.
  bool StoreCardCalibration(float scale, float offset);
  // The pair kept by StoreCardCalibration, as it was given; false if none.
  bool GetStoredCardCalibration(float pair[2]);
  // The color camera's lens numbers at 640x480 (0x2E with selector 0x100):
  // the focal length across and down and the picture's center, in pixels.
  // False without a sensor.
  bool GetLensNumbers(float numbers[4]);

  // Queues the frame buffer described by the request (code 0x05) at
  // request_address. Its completion routine runs once a frame fills it.
  X_STATUS QueueFrameBuffer(uint32_t request_address);
  // For a request completed later (0x0F, 0x23): its completion routine is
  // called on the camera's thread. X_STATUS_PENDING, or X_STATUS_SUCCESS for
  // one without a routine.
  X_STATUS QueueAsyncCompletion(uint32_t request_address);
  // What a title sets of the color stream (0x23).
  struct ColorSettings {
    // With the window on, color is the 640x480 of the sensor's full
    // 1280x960 picture centered window_x, window_y full-resolution pixels
    // from its center, rather than all of it at half the resolution. A
    // title's identity runtime keeps it on a player's face.
    bool window = false;
    int32_t window_x = 0;
    int32_t window_y = 0;
    // With manual exposure, the exposure time in milliseconds and the red,
    // green and blue gains of the sensor's, 0 for one the title leaves to the
    // camera. 4D5308C9 sets the time and the green gain, for its pictures
    // of the players; the identity runtime all of them, until the face is
    // bright enough.
    bool manual_exposure = false;
    float exposure_ms = 0.0f;
    float gains[3] = {};
    // The part of the picture the camera's own exposure measures, as
    // fractions of it: left, top, width, height. 4D5308C9 moves it.
    float metering[4] = {0.1f, 0.1f, 0.8f, 0.8f};
  };
  // In effect once the request setting them completes (QueueAsyncCompletion).
  void SetColorSettings(const ColorSettings& settings);
  // The exposure time in milliseconds and the gains in use, as a title reads
  // them back.
  void GetColorExposure(float& exposure_ms, float gains[3]);
  // The metering window the camera uses, as ColorSettings has it; false if
  // it's not the camera's.
  bool GetColorMetering(float window[4]);
  // Whether the exposure titles ask for is set on the sensor's color chip
  // (kinect_color_exposure, with a Kinect whose chip answers), rather than
  // left to the camera.
  bool HasChipExposure();

  void Shutdown();

 private:
  void OpenCamera();
  // ApplyCardCalibration with the lock held.
  void ApplyCardCalibrationLocked(float scale, float offset,
                                  const char* source);
  void StartWorker();
  void StartStreaming();
  static uint64_t FrameTimeMs();
  void OnDepthFrame(const uint8_t* data, size_t size);
  void OnColorFrame(const uint8_t* data, size_t size);
  void WorkerMain();
  // Fills the request's buffer from data, sets its sequence number and
  // timestamp and calls its completion routine. Without the lock held.
  void CompleteFrameBuffer(uint32_t request_address, const uint8_t* data,
                           uint32_t size, uint32_t frame_number,
                           uint64_t timestamp_ms);

  KernelState* kernel_state_;
  std::mutex mutex_;
  std::condition_variable frame_or_buffer_;
  bool camera_opened_ = false;
  std::unique_ptr<KinectCamera> camera_;
  std::unique_ptr<KinectRecorder> recorder_;
  bool synthetic_ = false;
  // The calibration card pair put in force by 0x28, in place of the one the
  // sensor keeps, if any.
  bool card_pair_applied_ = false;
  float applied_card_pair_[2] = {1.0f, 0.0f};
  bool streaming_ = false;
  bool stopping_ = false;
  // Frame buffers waiting, per stream the request names.
  std::deque<uint32_t> depth_buffers_;
  std::deque<uint32_t> color_buffers_;
  std::deque<uint32_t> async_requests_;
  std::vector<uint8_t> frame_;
  bool frame_ready_ = false;
  uint64_t frame_time_ms_ = 0;
  uint64_t color_frame_time_ms_ = 0;
  // Whether color comes from the sensor rather than being a placeholder.
  bool real_color_ = false;
  std::vector<uint8_t> color_frame_;
  bool color_frame_ready_ = false;
  ColorSettings color_settings_;
  // Asked for, with the request setting them not completed yet.
  ColorSettings next_color_settings_;
  void ApplyColorExposure();
  // The full detail view the camera is to send for the window of
  // next_color_settings_ (kinect_full_detail_window), and what the color
  // frame waiting shows.
  KinectCamera::ColorView color_view_;
  KinectCamera::ColorView color_frame_view_;
  void UpdateColorView();
  // Whether titles match color to depth, with the lock held.
  bool IsColorUntouched() const;
  // Whether the color frame waiting can be handed over with color_settings_.
  bool ColorFrameHasSettings() const;
  // The generation of the color settings, which completing a 0x23 request
  // advances. Only the worker touches it.
  uint8_t color_settings_generation_ = 0;
  uint32_t color_frames_received_ = 0;
  uint32_t depth_frame_number_ = 0;
  uint32_t color_frame_number_ = 0;
  uint32_t frames_received_ = 0;
  std::atomic<bool> worker_running_ = false;
  std::atomic<bool> needs_simulated_motor_ = false;
  object_ref<XHostThread> worker_;
};

}  // namespace nui
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_NUI_PSCAM_DEVICE_H_
