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

#ifndef XENIA_KERNEL_NUI_KINECT_CAMERA_H_
#define XENIA_KERNEL_NUI_KINECT_CAMERA_H_

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>

namespace xe {
namespace kernel {
namespace nui {

// The distance a Kinect's raw 11-bit depth value stands for, 0 for no reading.
// An approximation of the sensor's curve, good to a couple of percent, rather
// than one from the sensor's own calibration.
uint16_t KinectRawDepthToMillimeters(uint32_t raw);

// What a Kinect's camera knows about itself from the factory, which the
// console's camera driver reads as the sensor starts.
struct KinectCalibration {
  // Centimeters: from its depth camera to its infrared projector and to its
  // color camera, and the distance, with the size of a depth pixel there (at
  // 1280 pixels across), the raw values are measured from.
  float emitter_distance = 0.0f;
  float color_distance = 0.0f;
  float reference_distance = 0.0f;
  float reference_pixel_size = 0.0f;
  // What is added to the raw values, in steps of four.
  uint32_t const_shift = 0;
  // The sensor's own correction: millimeters = (calculated - offset) / scale.
  float depth_scale = 1.0f;
  float depth_offset = 0.0f;
  // The same from the console's Kinect calibration card, if it was ever used
  // with the sensor, which keeps it.
  float field_scale = 1.0f;
  float field_offset = 0.0f;
  // The sensor's firmware, of which a title asks, and what else it says with
  // it.
  uint8_t version_major = 0;
  uint8_t version_minor = 0;
  uint16_t version_build = 0;
  uint32_t chip = 0;
  uint16_t fpga = 0;
  uint8_t dates[6] = {};
  // Where the color camera sees what each depth pixel does, less what depends
  // on its distance: the factors of two curves. Without them
  // (HasColorMatching), all 0.
  static constexpr uint32_t kColorMatchingWords = 29;
  uint32_t color_matching[kColorMatchingWords] = {};
  bool HasColorMatching() const { return color_matching[0] != 0; }
};
// Recordings hold it as it is, those of older builds only up to the version.
constexpr size_t kKinectCalibrationOldSize = 36;
static_assert(offsetof(KinectCalibration, version_major) ==
              kKinectCalibrationOldSize);
static_assert(sizeof(KinectCalibration) == 168);

// The millimeters each raw depth value stands for, as the console's camera
// driver works them out from the sensor's calibration, or, without one, as
// KinectRawDepthToMillimeters does. As on the console, 0 for what isn't
// between 800 and 4000 mm.
constexpr uint32_t kKinectDepthTableSize = 2048;
void MakeKinectDepthTable(const KinectCalibration* calibration,
                          uint16_t table[kKinectDepthTableSize]);

class KinectRecorder;

// A Kinect for Xbox 360 (model 1414) on the host, read over USB with libusb,
// which is loaded when first needed so it isn't a dependency otherwise.
// Streams in the sensor's own formats, which is what the console's camera
// driver hands titles: depth at 640x480, 11 bits per pixel packed big-endian,
// and color at 640x480, 8-bit Bayer.
class KinectCamera {
 public:
  static constexpr uint32_t kDepthWidth = 640;
  static constexpr uint32_t kDepthHeight = 480;
  static constexpr uint32_t kDepthFrameBytes =
      kDepthWidth * kDepthHeight * 11 / 8;
  static constexpr uint32_t kColorWidth = 640;
  static constexpr uint32_t kColorHeight = 480;
  static constexpr uint32_t kColorFrameBytes = kColorWidth * kColorHeight;
  // The color camera's whole picture at full detail, 1280x1024. The 640x480
  // one is its top 960 rows at half the detail.
  static constexpr int32_t kFullDetailWidth = 1280;
  // The furthest right and down a view of it can be: the camera takes 32 rows
  // more than it passes on.
  static constexpr int32_t kMaxColorViewX = 640;
  static constexpr int32_t kMaxColorViewY = 512;

  // What a color frame shows of the color camera's picture.
  struct ColorView {
    // The kColorWidth x kColorHeight of the full detail picture with its top
    // left at x, y, rather than all of it at half the detail.
    bool full_detail = false;
    // Even, so that the mosaic's colors stay where they are.
    int32_t x = 0;
    int32_t y = 0;
    bool operator==(const ColorView&) const = default;
  };

  // Called on the USB event thread with each complete frame and the sensor's
  // timestamp for it.
  using FrameCallback =
      std::function<void(const uint8_t* data, size_t size, uint32_t timestamp)>;

  // A recording playing (kinect_playback_path), or a Kinect. Null if there's
  // none, or no libusb, or no permission to open it. storage_root is for
  // cameras that keep files of their own; the Kinect has none.
  static std::unique_ptr<KinectCamera> Open(
      const std::filesystem::path& storage_root);
  virtual ~KinectCamera() = default;

  // Starts depth, and color too if color_callback isn't null - without
  // failing if only color can't be started.
  virtual bool Start(FrameCallback depth_callback,
                     FrameCallback color_callback) = 0;
  virtual bool IsColorStreaming() const = 0;
  // Whether color comes registered to depth already, each color pixel showing
  // what the depth pixel in its place does, rather than as the Kinect's color
  // camera, beside its depth camera, sees it.
  virtual bool IsColorRegistered() const { return false; }
  // Whether the camera can send color at full detail (SetColorView). It may
  // stop being able to, and then goes back to sending the whole picture.
  virtual bool HasColorViews() const { return false; }
  // What color is to show. Returns right away: the frames already on their way
  // show what they did before, see GetColorFrameView.
  virtual void SetColorView(const ColorView& view) {}
  // Whether frames don't show what SetColorView last asked for yet.
  virtual bool IsColorViewPending() const { return false; }
  // What the frame the color callback is being called with shows. Only on the
  // thread calling it.
  virtual ColorView GetColorFrameView() const { return {}; }
  // The sensor's calibration, null if it has none to read.
  virtual const KinectCalibration* GetCalibration() const { return nullptr; }
  // Whether titles should be given a simulated tilt motor, the camera having
  // none of its own.
  virtual bool NeedsSimulatedMotor() const { return false; }
  // How color is exposed: the time, and the red, green and blue gains. 0 for
  // what the camera is to choose: its own time, or, for a gain, what keeps its
  // white balance beside the green one.
  struct ColorExposure {
    float time_ms = 0.0f;
    float gains[3] = {};
  };
  // What the color camera exposes with now. False if it can't tell.
  virtual bool GetColorExposure(ColorExposure& exposure) const { return false; }
  // Has the color camera expose like this rather than by itself, or, without
  // one, by itself again. False if it can't be told. Done on another thread,
  // once the streams run.
  virtual bool SetColorExposure(const ColorExposure* exposure) { return false; }
  // Whether color frames don't have what SetColorExposure last asked for yet.
  virtual bool IsColorExposurePending() const { return false; }
  // The part of the color picture the camera's own exposure measures, as
  // fractions of it: left, top, width, height. False if it can't be told or
  // can't tell. Set on another thread, once the streams run.
  virtual bool SetColorMetering(const float window[4]) { return false; }
  virtual bool GetColorMetering(float window[4]) const { return false; }
  // What the frames are still to be multiplied by, if more was asked for than
  // the camera reaches.
  virtual float GetColorGainLeft() const { return 1.0f; }
  // For recording frames of its own beside the ones titles get, such as a
  // webcam's pictures. Set before Start.
  virtual void SetRecorder(KinectRecorder* recorder) {}
  virtual void Stop() = 0;
};

// Leaves an open sensor as a stop does (streams and projector off, light off),
// for a process about to end without closing it: the app's quit skips every
// destructor. Waits for the sensor no longer than 2 seconds. Does nothing
// without a sensor.
void LeaveKinectStopped();

// For measuring how long frames take to reach titles: an event as a frame
// passes a stage, with a value, to kinect_timing_log (milliseconds since its
// first event). Does nothing without it.
void LogKinectTiming(const char* event, double value = 0.0);

// The raw depth value a Kinect for Xbox 360 reports for a distance, the
// inverse of KinectRawDepthToMillimeters: 2047, no reading, for 0 and for
// distances outside the sensor's range. For depth from other sources.
uint16_t MillimetersToKinectRawDepth(uint32_t millimeters);

// A frame of raw depth values (KinectCamera::kDepthWidth x kDepthHeight) to and
// from the sensor's 11-bit big-endian packing (KinectCamera::kDepthFrameBytes).
void PackKinectDepth(const uint16_t* raw, uint8_t* packed);
void UnpackKinectDepth(const uint8_t* packed, uint16_t* raw);

// The Kinect's motor device: its tilt motor, which tilts the sensor to an
// angle relative to gravity it measures with its accelerometer, and its LED.
class KinectMotor {
 public:
  static constexpr int kMaxTiltDegrees = 27;
  // About this many accelerometer counts make 1 g.
  static constexpr float kCountsPerG = 819.0f;

  enum class Led : uint16_t {
    kOff = 0,
    kGreen = 1,
    kRed = 2,
    kYellow = 3,
    // What the Kinect shows when nothing on the host drives it.
    kBlinkGreen = 4,
    kBlinkRedYellow = 6,
  };
  enum class TiltStatus : uint8_t {
    kStopped = 0,
    kAtLimit = 1,
    kMoving = 4,
  };
  // The console's kernel reads the motor every 15 ms and keeps the
  // accelerometer's mean over the last 30 and the last 60 reads, which xam
  // hands titles beside the latest read (kernel 17559 0x80156454 and
  // 0x801578F0, as found by davicarlos for Kixenia,
  // https://github.com/davicarlos/kixenia, docs/kixenia/kinect/
  // windows-runtime-1.8.md, section 9.5).
  static constexpr int kFilteredReads = 30;
  static constexpr int kGravityReads = 60;
  struct State {
    // x, y and z: with the sensor level, y is about kCountsPerG and z grows as
    // it tilts up. The latest read, and the means of the last kFilteredReads
    // and kGravityReads.
    int16_t accel[3];
    int16_t filtered[3];
    int16_t gravity[3];
    int8_t tilt_half_degrees;
    TiltStatus status;
  };

  // Null if there is no Kinect motor, no libusb, or no permission to open it.
  // With a recording playing (kinect_playback_path), a simulated one.
  static std::unique_ptr<KinectMotor> Open();
  // A motor that reaches any tilt it's given about as fast as the real one,
  // so titles' tilting runs as it would, for cameras without one.
  static std::unique_ptr<KinectMotor> CreateSimulated();
  // Where the simulated motor has tilted to, in degrees up.
  static float SimulatedTiltDegrees();
  virtual ~KinectMotor() = default;

  virtual bool SetLed(Led led) = 0;
  // Starts tilting to the angle, clamped to kMaxTiltDegrees either way.
  virtual bool SetTilt(int degrees) = 0;
  // Stops the motor where it is.
  virtual bool StopTilt() = 0;
  virtual bool GetState(State& state) = 0;
};

// Writes the frames a Kinect streams to a file, for playing back later with
// kinect_playback_path - to test titles without anyone in front of the sensor.
class KinectRecorder {
 public:
  // The stream a recorded frame is from.
  enum class Stream : uint32_t {
    kDepth = 0,
    kColor = 1,
    // Color registered to depth (KinectCamera::IsColorRegistered).
    kRegisteredColor = 2,
    // A webcam's picture as it came, which a webcam standing in for the
    // Kinect makes its depth and color from: its width and height (16 bits
    // each) and how much of the webcam's view it shows (a float, see
    // kinect_webcam_fov), then RGB, 3 bytes a pixel. Not for titles.
    kWebcam = 3,
    // The sensor's KinectCalibration, once, before its frames. Recordings
    // made by builds that know more of the sensor hold more after it.
    kCalibration = 4,
    // The motor's KinectMotor::State, before each depth frame, in recordings
    // made with kinect_test_record_motor.
    kMotorState = 5,
  };

  explicit KinectRecorder(const std::filesystem::path& path);
  ~KinectRecorder();
  void AddFrame(Stream stream, const uint8_t* data, size_t size);

 private:
  std::mutex mutex_;
  FILE* file_ = nullptr;
  std::chrono::steady_clock::time_point start_;
};

}  // namespace nui
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_NUI_KINECT_CAMERA_H_
