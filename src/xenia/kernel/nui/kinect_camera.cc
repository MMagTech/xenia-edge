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

#include "xenia/kernel/nui/kinect_camera.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "xenia/base/cvar.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/base/math.h"
#include "xenia/base/memory.h"
#include "xenia/base/platform.h"
#include "xenia/base/string.h"
#include "xenia/kernel/nui/kinect_libusb.h"
#include "xenia/kernel/nui/pscam_device.h"

#if XE_PLATFORM_LINUX
#include <fcntl.h>
#include <unistd.h>
#endif

DEFINE_bool(kinect_mirror, false,
            "Flip the Kinect's depth and color left to right. Titles' trackers "
            "take the sensor's own orientation: flipped, a left arm reads as a "
            "right one.",
            "Kernel");

DEFINE_path(kinect_timing_log, "",
            "For measuring the Kinect's delay: write when each frame passes "
            "each stage on its way to a title to this CSV file - from the "
            "sensor (depth and color), the title's frame buffers queued and "
            "filled, the skeletons it tracks.",
            "Kernel");

DEFINE_bool(kinect_color_exposure, true,
            "Have the Kinect's color camera expose as Kinect titles ask, and "
            "read back what it exposes with, as the console's camera driver "
            "does. Off, the camera exposes by itself, the gains titles ask "
            "for multiply its pictures, and titles read back 1.0 ms and "
            "gains of 1.0 whatever the camera uses.",
            "Kernel");

DEFINE_path(kinect_playback_path, "",
            "Play a recording made with kinect_record_path to Kinect titles, "
            "over and over, instead of streaming from a Kinect.",
            "Kernel");

namespace xe {
namespace kernel {
namespace nui {

// Each frame of a recording: a header, then the frame as the sensor sent it.
struct KinectRecordingFrame {
  uint32_t stream;   // KinectRecorder::Stream.
  uint32_t time_ms;  // Since the recording started.
  uint32_t size;
};

void LogKinectTiming(const char* event, double value) {
  if (cvars::kinect_timing_log.empty()) {
    return;
  }
  static std::mutex mutex;
  static FILE* file = nullptr;
  static bool failed = false;
  static std::chrono::steady_clock::time_point start;
  const auto now = std::chrono::steady_clock::now();
  std::lock_guard<std::mutex> lock(mutex);
  if (!file) {
    if (failed) {
      return;
    }
    file = xe::filesystem::OpenFile(cvars::kinect_timing_log, "w");
    if (!file) {
      failed = true;
      XELOGW("Kinect: can't write the timing log {}",
             xe::strip_pii(xe::path_to_utf8(cvars::kinect_timing_log)));
      return;
    }
    // A line at a time, so quitting loses none.
    std::setvbuf(file, nullptr, _IOLBF, 1 << 16);
    std::fputs("ms,event,value\n", file);
    start = now;
  }
  std::fprintf(file, "%.2f,%s,%g\n",
               std::chrono::duration<double, std::milli>(now - start).count(),
               event, value);
}

KinectRecorder::KinectRecorder(const std::filesystem::path& path) {
  file_ = xe::filesystem::OpenFile(path, "wb");
  if (file_) {
    XELOGI("Kinect: recording to {}", xe::strip_pii(xe::path_to_utf8(path)));
  } else {
    XELOGW("Kinect: can't record to {}", xe::strip_pii(xe::path_to_utf8(path)));
  }
  start_ = std::chrono::steady_clock::now();
}

KinectRecorder::~KinectRecorder() {
  if (file_) {
    fclose(file_);
  }
}

void KinectRecorder::AddFrame(Stream stream, const uint8_t* data, size_t size) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!file_) {
    return;
  }
  KinectRecordingFrame header;
  header.stream = uint32_t(stream);
  header.time_ms =
      uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now() - start_)
                   .count());
  header.size = uint32_t(size);
  fwrite(&header, sizeof(header), 1, file_);
  fwrite(data, 1, size, file_);
}

namespace {

// What a recording says the motor read, for the simulated motor.
void SetRecordedMotorState(const KinectMotor::State& state);

// Plays a recording back, at the pace it was made, looping at its end.
class KinectCameraPlayback : public KinectCamera {
 public:
  ~KinectCameraPlayback() override {
    Stop();
    if (file_) {
      fclose(file_);
    }
  }

  bool Initialize(const std::filesystem::path& path) {
    file_ = xe::filesystem::OpenFile(path, "rb");
    if (!file_) {
      XELOGW("Kinect: can't open the recording {}",
             xe::strip_pii(xe::path_to_utf8(path)));
      return false;
    }
    XELOGI("Kinect: playing the recording {}",
           xe::strip_pii(xe::path_to_utf8(path)));
    // The sensor's calibration comes first, in recordings that have it, and
    // in those made by builds that know more of the sensor, with more after
    // the part read here.
    KinectRecordingFrame header;
    has_calibration_ =
        fread(&header, sizeof(header), 1, file_) == 1 &&
        header.stream == uint32_t(KinectRecorder::Stream::kCalibration) &&
        header.size >= kKinectCalibrationOldSize &&
        fread(&calibration_,
              header.size >= sizeof(calibration_) ? sizeof(calibration_)
                                                  : kKinectCalibrationOldSize,
              1, file_) == 1;
    std::fseek(file_, 0, SEEK_SET);
    if (has_calibration_) {
      XELOGI(
          "Kinect: the recording's calibration: correction {:.4f} and {:.1f} "
          "mm, calibration card {:.4f} and {:.1f} mm{}",
          calibration_.depth_scale, calibration_.depth_offset,
          calibration_.field_scale, calibration_.field_offset,
          calibration_.HasColorMatching() ? ""
                                          : ", no matching of color to depth");
    } else {
      XELOGI(
          "Kinect: the recording holds no calibration, so depth goes by the "
          "general formula");
    }
    return true;
  }

  const KinectCalibration* GetCalibration() const override {
    return has_calibration_ ? &calibration_ : nullptr;
  }

  bool Start(FrameCallback depth_callback,
             FrameCallback color_callback) override {
    if (running_) {
      return true;
    }
    depth_callback_ = std::move(depth_callback);
    color_callback_ = std::move(color_callback);
    running_ = true;
    thread_ = std::thread([this]() { PlayerMain(); });
    return true;
  }

  bool IsColorStreaming() const override { return bool(color_callback_); }
  // From the first color frame read: recordings hold one kind.
  bool IsColorRegistered() const override { return color_registered_; }

  void Stop() override {
    if (!running_.exchange(false)) {
      return;
    }
    if (thread_.joinable()) {
      thread_.join();
    }
  }

 private:
  void PlayerMain() {
    using clock = std::chrono::steady_clock;
    std::vector<uint8_t> frame;
    auto loop_start = clock::now();
    while (running_) {
      KinectRecordingFrame header;
      if (fread(&header, sizeof(header), 1, file_) != 1 ||
          header.size > 4 * 1024 * 1024) {
        if (std::ftell(file_) <= long(sizeof(header))) {
          XELOGW("Kinect: the recording has no frames");
          return;
        }
        std::fseek(file_, 0, SEEK_SET);
        loop_start = clock::now();
        continue;
      }
      frame.resize(header.size);
      if (fread(frame.data(), 1, frame.size(), file_) != frame.size()) {
        std::fseek(file_, 0, SEEK_SET);
        loop_start = clock::now();
        continue;
      }
      const auto due = loop_start + std::chrono::milliseconds(header.time_ms);
      while (running_ && clock::now() < due) {
        std::this_thread::sleep_for(std::min<clock::duration>(
            due - clock::now(), std::chrono::milliseconds(50)));
      }
      if (header.stream == uint32_t(KinectRecorder::Stream::kMotorState)) {
        KinectMotor::State state;
        if (frame.size() == sizeof(state)) {
          std::memcpy(&state, frame.data(), sizeof(state));
          SetRecordedMotorState(state);
        }
        continue;
      }
      const bool registered =
          header.stream == uint32_t(KinectRecorder::Stream::kRegisteredColor);
      const bool color =
          registered ||
          header.stream == uint32_t(KinectRecorder::Stream::kColor);
      // Nothing else is for titles: a webcam's own pictures, the calibration,
      // which was read as the recording opened, and whatever later builds add.
      if (!color && header.stream != uint32_t(KinectRecorder::Stream::kDepth)) {
        continue;
      }
      if (color) {
        color_registered_ = registered;
      }
      const FrameCallback& callback = color ? color_callback_ : depth_callback_;
      if (running_ && callback) {
        callback(frame.data(), frame.size(), header.time_ms);
      }
    }
  }

  FILE* file_ = nullptr;
  FrameCallback depth_callback_;
  FrameCallback color_callback_;
  std::atomic<bool> running_ = false;
  std::atomic<bool> color_registered_ = false;
  std::thread thread_;
  bool has_calibration_ = false;
  KinectCalibration calibration_;
};

// With a recording playing, a motor that reaches any tilt it's given about
// as fast as the real one, so titles' tilting runs as it would.
// The simulated motor's tilt, one for the process: cameras without a motor
// of their own draw what a sensor tilted this way would see.
class SimulatedTilt {
 public:
  static SimulatedTilt& Get() {
    static SimulatedTilt tilt;
    return tilt;
  }

  void Set(int degrees) {
    std::lock_guard<std::mutex> lock(mutex_);
    from_degrees_ = CurrentDegrees();
    to_degrees_ = float(std::clamp(degrees, -KinectMotor::kMaxTiltDegrees,
                                   KinectMotor::kMaxTiltDegrees));
    move_start_ = std::chrono::steady_clock::now();
  }

  void Stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    from_degrees_ = to_degrees_ = CurrentDegrees();
  }

  // From here on the motor reads what it read as a recording was made,
  // whatever is asked of it: the pictures don't move either.
  void SetRecorded(const KinectMotor::State& state) {
    std::lock_guard<std::mutex> lock(mutex_);
    recorded_ = state;
  }

  std::optional<KinectMotor::State> recorded() {
    std::lock_guard<std::mutex> lock(mutex_);
    return recorded_;
  }

  // The angle now, and whether it's still on its way.
  float Degrees(bool* moving = nullptr) {
    std::lock_guard<std::mutex> lock(mutex_);
    const float degrees = CurrentDegrees();
    if (moving) {
      *moving = degrees != to_degrees_;
    }
    return degrees;
  }

 private:
  // About as fast as the real motor.
  static constexpr float kDegreesPerSecond = 15.0f;

  float CurrentDegrees() const {
    const float elapsed = std::chrono::duration<float>(
                              std::chrono::steady_clock::now() - move_start_)
                              .count();
    const float distance = to_degrees_ - from_degrees_;
    const float moved = elapsed * kDegreesPerSecond;
    if (moved >= std::abs(distance)) {
      return to_degrees_;
    }
    return from_degrees_ + std::copysign(moved, distance);
  }

  std::mutex mutex_;
  float from_degrees_ = 0.0f;
  float to_degrees_ = 0.0f;
  std::chrono::steady_clock::time_point move_start_;
  std::optional<KinectMotor::State> recorded_;
};

void SetRecordedMotorState(const KinectMotor::State& state) {
  SimulatedTilt::Get().SetRecorded(state);
}

class KinectMotorSimulated : public KinectMotor {
 public:
  bool SetLed(Led led) override { return true; }

  bool SetTilt(int degrees) override {
    SimulatedTilt::Get().Set(degrees);
    return true;
  }

  bool StopTilt() override {
    SimulatedTilt::Get().Stop();
    return true;
  }

  bool GetState(State& state) override {
    if (const auto recorded = SimulatedTilt::Get().recorded()) {
      state = *recorded;
      return true;
    }
    bool moving;
    const float degrees = SimulatedTilt::Get().Degrees(&moving);
    const float radians = degrees * 3.14159265f / 180.0f;
    state.accel[0] = 0;
    state.accel[1] = int16_t(std::lround(kCountsPerG * std::cos(radians)));
    state.accel[2] = int16_t(std::lround(kCountsPerG * std::sin(radians)));
    // A simulated accelerometer doesn't shake, so its means are the same.
    for (int i = 0; i < 3; ++i) {
      state.filtered[i] = state.gravity[i] = state.accel[i];
    }
    state.tilt_half_degrees = int8_t(std::lround(degrees * 2.0f));
    state.status = moving ? TiltStatus::kMoving : TiltStatus::kStopped;
    return true;
  }
};

}  // namespace

uint16_t KinectRawDepthToMillimeters(uint32_t raw) {
  // 2047 is no reading. The tangent passes 90 degrees just past 1084.
  if (raw >= 1084) {
    return 0;
  }
  const double meters = 0.1236 * std::tan(double(raw) / 2842.5 + 1.1863);
  if (meters <= 0.0 || meters * 1000.0 > 8191.0) {
    return 0;
  }
  return uint16_t(meters * 1000.0 + 0.5);
}

// As the console's camera driver does (kernel 17559, 0x8014E330), found by
// davicarlos for Kixenia (https://github.com/davicarlos/kixenia,
// src/xenia/kernel/util/depth_table.h); the curve itself is the one
// libfreenect has (https://github.com/OpenKinect/libfreenect,
// src/registration.c). Microsoft's Kinect
// for Windows driver (SDK 1.8) builds its own the same way, with the same
// constants, 2048 entries and 800 to 4000 mm window, but without either
// correction.
void MakeKinectDepthTable(const KinectCalibration* calibration,
                          uint16_t table[kKinectDepthTableSize]) {
  constexpr double kNearestMm = 800.0;
  constexpr double kFarthestMm = 4000.0;
  table[0] = 0;
  for (uint32_t raw = 1; raw < kKinectDepthTableSize; ++raw) {
    double mm = 0.0;
    if (calibration) {
      const KinectCalibration& c = *calibration;
      const double shift = (double(raw) - 4.0 * c.const_shift) * 0.25 *
                           double(c.reference_pixel_size);
      const double z = 10.0 * (shift * double(c.reference_distance) /
                                   (double(c.emitter_distance) - shift) +
                               double(c.reference_distance));
      if (z > 0.0) {
        mm = ((z - double(c.depth_offset)) / double(c.depth_scale) -
              double(c.field_offset)) /
             double(c.field_scale);
      }
    } else {
      mm = KinectRawDepthToMillimeters(raw);
    }
    table[raw] = mm > kNearestMm && mm < kFarthestMm ? uint16_t(mm) : 0;
  }
}

uint16_t MillimetersToKinectRawDepth(uint32_t millimeters) {
  constexpr uint16_t kNoReading = 2047;
  if (!millimeters) {
    return kNoReading;
  }
  const double raw =
      2842.5 * (std::atan(double(millimeters) / 123.6) - 1.1863) + 0.5;
  // Nearer than raw 0 reaches, the sensor sees nothing either.
  if (raw < 0.0 || raw >= 1084.0) {
    return kNoReading;
  }
  const uint16_t value = uint16_t(raw);
  return KinectRawDepthToMillimeters(value) ? value : kNoReading;
}

void PackKinectDepth(const uint16_t* raw, uint8_t* packed) {
  constexpr size_t kPixels =
      size_t(KinectCamera::kDepthWidth) * KinectCamera::kDepthHeight;
  uint32_t bits = 0;
  uint32_t bit_count = 0;
  for (size_t i = 0; i < kPixels; ++i) {
    bits = (bits << 11) | (raw[i] & 0x7FF);
    bit_count += 11;
    while (bit_count >= 8) {
      bit_count -= 8;
      *packed++ = uint8_t(bits >> bit_count);
    }
  }
}

void UnpackKinectDepth(const uint8_t* packed, uint16_t* raw) {
  constexpr size_t kPixels =
      size_t(KinectCamera::kDepthWidth) * KinectCamera::kDepthHeight;
  uint32_t bits = 0;
  uint32_t bit_count = 0;
  for (size_t i = 0; i < kPixels; ++i) {
    while (bit_count < 11) {
      bits = (bits << 8) | *packed++;
      bit_count += 8;
    }
    bit_count -= 11;
    raw[i] = uint16_t((bits >> bit_count) & 0x7FF);
  }
}

#if XE_PLATFORM_LINUX
namespace {

// Leaves the sensor stopped when the process is told to end. A signal ends
// the process with nothing of ours run, and the sensor would go on streaming
// with its projector lit and nobody reading it. So while a sensor is open,
// SIGTERM, SIGINT and SIGHUP first run what's added here, on a thread of
// their own, and then end the process as they would have. An alarm ends it
// anyway should the sensor not answer.
class EndSignals {
 public:
  // 0 if it couldn't be set up.
  static int Add(std::function<void()> leave_stopped) {
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.watching) {
      int ends[2];
      if (pipe2(ends, O_CLOEXEC) != 0) {
        return 0;
      }
      wake_ = ends[1];
      std::thread(Watch, ends[0]).detach();
      for (int number : {SIGTERM, SIGINT, SIGHUP}) {
        // Not over a handler somebody else set.
        struct sigaction now;
        if (sigaction(number, nullptr, &now) != 0 ||
            (now.sa_flags & SA_SIGINFO) || now.sa_handler != SIG_DFL) {
          continue;
        }
        struct sigaction ours = {};
        ours.sa_handler = OnSignal;
        sigemptyset(&ours.sa_mask);
        sigaction(number, &ours, nullptr);
      }
      state.watching = true;
    }
    state.added.emplace(++state.last, std::move(leave_stopped));
    return state.last;
  }

  static void Remove(int added) {
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.added.erase(added);
  }

  // Runs what's added now, for a process that is about to end without
  // destroying anything (the window closing). Waits for it no longer than
  // `limit`.
  static void LeaveAllStopped(std::chrono::milliseconds limit) {
    auto done = std::make_shared<std::promise<void>>();
    std::future<void> finished = done->get_future();
    std::thread([done] {
      State& state = GetState();
      {
        std::lock_guard<std::mutex> lock(state.mutex);
        for (auto& [added, leave_stopped] : state.added) {
          leave_stopped();
        }
      }
      done->set_value();
    }).detach();
    finished.wait_for(limit);
  }

 private:
  struct State {
    std::mutex mutex;
    std::map<int, std::function<void()>> added;
    int last = 0;
    bool watching = false;
  };

  static State& GetState() {
    static State* state = new State();
    return *state;
  }

  // Only what a handler may do: wake the watcher with which signal it was.
  static void OnSignal(int number) {
    const int saved_errno = errno;
    alarm(kSecondsAllowed);
    const unsigned char byte = static_cast<unsigned char>(number);
    if (write(wake_, &byte, 1) != 1) {
      std::signal(number, SIG_DFL);
      raise(number);
    }
    errno = saved_errno;
  }

  static void Watch(int wake) {
    unsigned char number = 0;
    while (read(wake, &number, 1) != 1) {
    }
    {
      State& state = GetState();
      std::lock_guard<std::mutex> lock(state.mutex);
      for (auto& [added, leave_stopped] : state.added) {
        leave_stopped();
      }
    }
    std::signal(number, SIG_DFL);
    raise(number);
  }

  static constexpr unsigned kSecondsAllowed = 2;
  static inline int wake_ = -1;
};

constexpr uint16_t kVendorMicrosoft = 0x045E;
constexpr uint16_t kProductKinectCamera = 0x02AE;
constexpr uint16_t kProductKinectMotor = 0x02B0;
// Isochronous packets: a 12-byte "RB" header, then frame data. The header's
// flag is the stream's base ORed with 1 for the start of a frame, 2 for the
// middle and 5 for the end.
constexpr unsigned char kDepthEndpoint = 0x82;
constexpr int kDepthPacketSize = 1760;
constexpr uint8_t kDepthFlagBase = 0x70;
constexpr unsigned char kColorEndpoint = 0x81;
constexpr int kColorPacketSize = 1920;
constexpr uint8_t kColorFlagBase = 0x80;
constexpr int kPacketsPerTransfer = 16;
constexpr int kTransferCount = 16;
constexpr unsigned int kControlTimeoutMs = 1600;

uint16_t LoadLe16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
uint32_t LoadLe32(const uint8_t* p) {
  return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 |
         uint32_t(p[3]) << 24;
}
void StoreLe16(uint8_t* p, uint16_t v) {
  p[0] = uint8_t(v);
  p[1] = uint8_t(v >> 8);
}

// The sensor's calibration, read as the console's camera driver does as the
// sensor starts. Which commands, and where what is in their replies, was found
// by davicarlos for Kixenia (https://github.com/davicarlos/kixenia,
// src/xenia/hid/kinect/usb_camera_libusb.cc), the first two being known from
// libfreenect (src/cameras.c). The last is a file in its flash, with the
// depth correction from the console's calibration card.
constexpr uint16_t kCommandGetVersion = 0x00;
constexpr int kVersionBytes = 18;
constexpr uint16_t kCommandGetFixedParameters = 0x04;
constexpr size_t kFixedParametersDistances = 94;
constexpr uint16_t kCommandGetParameter = 0x16;
constexpr uint16_t kParameterConstShift = 0x00;
constexpr uint16_t kParameterColorMatching = 0x40;
constexpr uint16_t kParameterDepthCorrection = 0xC0;
constexpr uint16_t kCommandListFiles = 0x13;
constexpr uint16_t kCommandReadFile = 0x10;
constexpr int kFileEntryBytes = 22;
constexpr uint32_t kFieldCalibrationFlashOffset = 0x3E00;
constexpr int kFieldCalibrationBytes = 16;

// The color sensor chip's own registers, which the camera reads and writes for
// the host with command 0x95 (as libfreenect does, https://github.com/
// OpenKinect/libfreenect, src/flags.c): 1, the register, with the top bit to
// write it, and the value. Their names are those of Linux's driver for the
// chip (drivers/media/i2c/mt9m111.c). Measured on a Kinect for Xbox 360 (model
// 1414) by the picture's brightness: a unit of the shutter is 54.2 us; a gain
// is its low 7 bits over 32, doubled by bit 7 and by bit 8, and bits 9 and 10
// do nothing; the shutter and gains written with bit 14 of the mode, its own
// exposure, off stay once it's on again, until it comes to others; and writing
// only the green gains doesn't move the others.
constexpr uint16_t kCommandSensorChip = 0x95;
constexpr uint16_t kChipWrite = 0x8000;
constexpr uint16_t kChipShutter = 0x009;
constexpr uint16_t kChipSync = 0x00D;
constexpr uint16_t kChipSyncStock = 0x0008;
constexpr uint16_t kChipSyncHold = 0x8000;
constexpr uint16_t kChipGreen1Gain = 0x02B;
constexpr uint16_t kChipBlueGain = 0x02C;
constexpr uint16_t kChipRedGain = 0x02D;
constexpr uint16_t kChipGreen2Gain = 0x02E;
constexpr uint16_t kChipReadModeA = 0x021;
constexpr uint16_t kChipMode = 0x106;
constexpr uint16_t kChipModeAutoExposure = 0x4000;
constexpr uint16_t kChipModeAutoWhiteBalance = 0x0002;
constexpr uint16_t kChipConsoleMode = 0x7482;
constexpr uint16_t kChipExposureLimits = 0x237;
// The part of the picture the chip's own exposure measures, which the chip's
// datasheet (Micron MT9M111, SOC1310 Rev. C) calls its auto exposure window:
// 0x226 its right boundary in the high byte and its left one in the low byte,
// 0x227 its bottom and top, each in 128ths of the picture from its left or top
// edge. The chip uses it with the mode's bits 2 and 3, backlight
// compensation, clear, as the console's mode has them; the Kinect's own mode
// has them set and measures a small middle window four times as heavily.
constexpr uint16_t kChipMeteringX = 0x226;
constexpr uint16_t kChipMeteringY = 0x227;
constexpr float kShutterUnitMs = 0.0542f;
// A shutter longer than a frame (615 units at 30 frames a second) is kept: the
// chip lengthens its own frames to fit, with the vertical blanking as it was
// (measured: 1843 units, 100 ms, gives 10 color frames a second; depth stays
// at 30). Its datasheet says the same of its own exposure, which slows the
// frame rate in low light.
constexpr uint16_t kMaxShutter = 0xFFFF;
constexpr float kMaxChipGain = 127.0f / 32.0f * 4.0f;
constexpr uint16_t kChipExposure[] = {kChipShutter, kChipGreen1Gain,
                                      kChipBlueGain, kChipRedGain,
                                      kChipGreen2Gain};

// What the console's camera driver sets the chip's own exposure up with as
// color starts, found by davicarlos for Kixenia (https://github.com/
// davicarlos/kixenia, docs/kixenia/kinect/windows-runtime-1.8.md, section
// 9.2). With what a Kinect has from power on, the exposure measured didn't
// move at all, whatever the brightness it was to reach; with these it does,
// both ways, and gives more light. Of the console's, only 0x257 and 0x258 are
// left out: the length of a 60 and a 50 Hz flicker period in quarter rows, as
// the chip's datasheet gives their defaults (537 and 644 there, 615 and 737
// on a Kinect from power-up, 612 and 736 on the console). With the console's,
// a dim room made for 12 frames a second instead of 30. 0x153 to 0x158 are the
// console's tone curve, the chip's gamma correction (its datasheet's gamma
// parameters 1 to 6), which is also all the contrast a console has. Measured
// on a Kinect for Xbox 360 (model 1414), one room, the same exposure: with the
// Kinect's own curve 2.6% of the picture was burnt out and its darkest quarter
// averaged 5 of 255; with the console's, none was and it averaged 29. The last
// has the chip expose afresh when written, whatever its shutter and gains were
// set to. They're in the console's order.
//
// One of them is written at every color start, with kinect_color_exposure or
// without, as the console's driver writes it: 0x021, the read mode. After the
// Kinect gets power its chip holds 0x8400 there; the first color start after
// that sets 0x8000 itself. With 0x021 at 0x8400 color comes at 15 frames a
// second instead of 30, and nothing the camera does at a later start puts it
// right (measured on a Kinect for Xbox 360, model 1414). 0x021 isn't put back
// when the sensor stops: 0x8000 is what any color start gives it.
//
// The console's driver writes 0x106, the operating mode, at every start too.
// That one chooses how the chip meters its exposure, so it stays with the
// rest of the console's exposure, under kinect_color_exposure.
constexpr uint16_t kChipConsoleSettings[][2] = {{0x238, 0x0440},
                                                {kChipReadModeA, 0x8000},
                                                {0x239, 0x1302},
                                                {0x23B, 0x1254},
                                                {0x25C, 0x1510},
                                                {0x25D, 0x1A15},
                                                {0x153, 0x2B1E},
                                                {0x154, 0x6247},
                                                {0x155, 0x9E80},
                                                {0x156, 0xC6B8},
                                                {0x157, 0xE1D5},
                                                {0x158, 0xEB10},
                                                {kChipMode, kChipConsoleMode},
                                                {0x22E, 0x1044},
                                                {0x22F, 0x9100},
                                                {kChipMeteringX, 0x730C},
                                                {kChipMeteringY, 0x730C},
                                                {kChipExposureLimits, 0x8080}};

// Written at every color start, not only for the console's exposure.
bool IsChipStartSetting(uint16_t reg) { return reg == kChipReadModeA; }

// The part of its 1280x1024 pixels the chip reads, and how. For the 640x480
// picture the camera has it read all of them at half the detail (read mode
// 0x8000) and shrink that to 640x512, of which the camera sends the first 480
// rows. Read at full detail (read mode 0), 640x512 of them take as long, so
// they come at 30 frames a second too: a sharp twice-size view of part of the
// picture, which the whole picture at full detail can't be (the camera's own
// 1280x1024 mode gives 10 frames a second). The console's camera driver
// writes the chip's area and read mode to it as well (davicarlos, Kixenia,
// docs/kixenia/kinect/windows-runtime-1.8.md, section 9.2), and titles get
// 640x480 at 30 frames a second with their color window on, which only such a
// view gives. Measured on a Kinect for Xbox 360 (model 1414): a view lands at
// exactly (column start - 0x68, row start - 0x1C) of the full detail picture,
// at 30.0 color and depth frames a second; with the sync register's hold bit
// set while writing, a change takes effect at the start of a frame and the
// chip leaves out exactly one frame. Starting color again doesn't set any of
// these back, so they're put back when the sensor stops and as it starts.
constexpr uint16_t kChipVersion = 0x000;
constexpr uint16_t kChipVersionKinect = 0x148C;
constexpr uint16_t kChipRowStart = 0x001;
constexpr uint16_t kChipColumnStart = 0x002;
constexpr uint16_t kChipWindowHeight = 0x003;
constexpr uint16_t kChipWindowWidth = 0x004;
constexpr uint16_t kChipReducerXZoom = 0x1A6;
constexpr uint16_t kChipReducerYZoom = 0x1A9;
constexpr uint16_t kChipFirstRow = 0x1C;
constexpr uint16_t kChipFirstColumn = 0x68;
constexpr uint16_t kChipRows = 1024;
constexpr uint16_t kChipColumns = 1280;
constexpr uint16_t kChipViewRows = 512;
constexpr uint16_t kChipReadModeHalfDetail = 0x8000;
constexpr uint16_t kChipReadModeFullDetail = 0x0000;
// After a change the chip leaves out a frame, so the first one showing it
// comes two frames of the camera's 60 MHz timestamp after the one before. Of
// 149 changes measured, it began to arrive 39 to 73 ms after the change was
// written, and frames from before the change began up to 8 ms after. All of
// that at 30 frames a second: an exposure longer than a frame makes every
// frame as long as itself, and the times here grow with it (FrameStretch).
constexpr uint32_t kChipFrameTicks = 2000000;
constexpr uint32_t kChipSkippedFrameTicks = 3000000;
constexpr auto kChipViewMinDelay = std::chrono::milliseconds(20);
// When the gap wasn't seen.
constexpr auto kChipViewMaxDelay = std::chrono::milliseconds(150);
// How long color may go without a whole frame at a full detail view, or after
// a change of view, before it's started again (CheckColorAtView): 15 frames at
// 30 a second.
constexpr auto kChipViewNoFrameLimit = std::chrono::milliseconds(500);
// That limit is no less than six frames as long as FrameStretch has them: 600
// ms at 10 frames a second, 800 ms at 7.5 and at any slower rate, since
// FrameStretch stops at four. While a view is on its way the chip leaves
// frames out by itself: the first one showing it had arrived up to 3.2 frames
// after the change was written (73 ms to begin and a frame to arrive, at 30 a
// second), and what it leaves out after an exposure at 10 or 7.5 frames a
// second isn't measured. And at slow frames a few damaged ones in a row are
// soon half a second, with the sensor sending all the while.
constexpr float kChipSlowNoFrameFrames = 6.0f;
// After color was started again, how long it has for its first whole frame
// before it's started once more. The camera takes longer over its first frame
// than over the next, and a start cut short by another would never get there.
// About a second is what a start had when color came back after all 28 stops
// measured (docs/kinect.md): a stop was then looked for once a second.
constexpr auto kChipRestartNoFrameLimit = std::chrono::milliseconds(1000);

float ChipGainToFloat(uint16_t value) {
  return float(value & 0x7F) / 32.0f * (value & 0x80 ? 2.0f : 1.0f) *
         (value & 0x100 ? 2.0f : 1.0f);
}

// A metering window's boundaries along one side, as 0x226 and 0x227 hold
// them, from a title's fractions of the picture. Rounded down: the console's
// own window, 0.1 to 0.9, is the 0x730C it writes.
uint16_t FractionsToMetering(float from, float size) {
  const int start = std::clamp(int(from * 128.0f), 0, 127);
  const int end = std::clamp(int((from + size) * 128.0f), start + 1, 128);
  return uint16_t(end << 8 | start);
}

uint16_t FloatToChipGain(float gain) {
  uint16_t doubled = 0;
  if (gain > 127.0f / 32.0f * 2.0f) {
    doubled = 0x180;
    gain /= 4.0f;
  } else if (gain > 127.0f / 32.0f) {
    doubled = 0x80;
    gain /= 2.0f;
  }
  return doubled | uint16_t(std::clamp(std::lround(gain * 32.0f), 1l, 127l));
}

class KinectCameraLinux : public KinectCamera {
 public:
  ~KinectCameraLinux() override {
    EndSignals::Remove(end_signals_);
    Stop();
    if (handle_) {
      usb_.libusb_release_interface(handle_, 0);
      if (kernel_driver_detached_) {
        usb_.libusb_attach_kernel_driver(handle_, 0);
      }
      usb_.libusb_close(handle_);
    }
    if (context_) {
      usb_.libusb_exit(context_);
    }
  }

  bool Initialize() {
    if (!usb_.Load()) {
      XELOGW("Kinect: libusb-1.0 isn't available, so the Kinect can't be used");
      return false;
    }
    if (usb_.libusb_init(&context_) < 0) {
      context_ = nullptr;
      return false;
    }
    handle_ = usb_.libusb_open_device_with_vid_pid(context_, kVendorMicrosoft,
                                                   kProductKinectCamera);
    if (!handle_) {
      XELOGW(
          "Kinect: no Kinect for Xbox 360 camera found, or no permission to "
          "open it (USB {:04x}:{:04x} needs a udev rule granting access)",
          kVendorMicrosoft, kProductKinectCamera);
      return false;
    }
    // The kernel's gspca_kinect webcam driver claims the camera.
    if (usb_.libusb_kernel_driver_active(handle_, 0) == 1) {
      if (usb_.libusb_detach_kernel_driver(handle_, 0) == 0) {
        kernel_driver_detached_ = true;
      }
    }
    int result = usb_.libusb_claim_interface(handle_, 0);
    if (result < 0) {
      XELOGW("Kinect: can't claim the camera: {}",
             usb_.libusb_error_name(result));
      return false;
    }
    // Replies a session that ended mid-command left unread.
    uint8_t stale[0x200];
    for (int i = 0; i < 16 && usb_.libusb_control_transfer(
                                  handle_, 0xC0, 0, 0, 0, stale, sizeof(stale),
                                  kControlTimeoutMs) > 0;
         ++i) {
    }
    XELOGI("Kinect: camera opened");
    ReadCalibration();
    return true;
  }

  const KinectCalibration* GetCalibration() const override {
    return has_calibration_ ? &calibration_ : nullptr;
  }

  bool Start(FrameCallback depth_callback,
             FrameCallback color_callback) override {
    if (running_) {
      return true;
    }
    // Every control transfer comes before the streams start: with transfers
    // in flight, libusb may run their callbacks inside a synchronous one, on
    // the caller's thread, which may hold the lock the callbacks take.
    const uint16_t mirror = cvars::kinect_mirror ? 0x01 : 0x00;
    // 11-bit packed depth, 640x480, 30 frames a second, as the sensor sees it,
    // which is what titles' trackers take.
    const bool depth_configured =
        WriteRegister(0x105, 0x00) &&  // Projector auto-cycle off.
        WriteRegister(0x06, 0x00) &&   // Depth stream off.
        WriteRegister(0x12, 0x03) &&   // 11-bit packed.
        WriteRegister(0x13, 0x01) &&   // 640x480.
        WriteRegister(0x14, 0x1E) &&   // 30 fps.
        WriteRegister(0x06, 0x02) &&   // Depth stream on.
        WriteRegister(0x17, mirror);
    if (!depth_configured) {
      XELOGW("Kinect: the camera didn't accept the depth stream settings");
      return false;
    }
    // 8-bit Bayer, 640x480, 30 frames a second.
    const bool color_configured =
        color_callback && WriteRegister(0x05, 0x00) &&  // Color stream off.
        WriteRegister(0x0C, 0x00) &&                    // Bayer.
        WriteRegister(0x0D, 0x01) &&                    // 640x480.
        WriteRegister(0x0E, 0x1E) &&                    // 30 fps.
        WriteRegister(0x05, 0x01) &&                    // Color stream on.
        WriteRegister(0x47, mirror);
    has_color_exposure_ = exposure_leaving_ = false;
    exposure_wanted_ = ColorExposure();
    exposure_wanted_manual_ = exposure_changed_ = false;
    metering_changed_ = false;
    metering_log_count_ = 0;
    color_restart_count_ = 0;
    exposure_frames_left_ = 0;
    has_chip_start_ = false;
    if (color_configured && cvars::kinect_color_exposure) {
      SetUpColorExposure();
    }
    if (color_configured && !has_color_exposure_) {
      SetUpColorChip();
    }
    // Views are set on the exposure's thread. A session that ended without
    // stopping may have left the chip on one.
    view_wanted_ = view_chip_ = view_frame_ = ColorView();
    view_changed_ = view_pending_ = view_on_chip_ = false;
    last_color_timestamp_ = 0;
    color_frame_ticks_ = kChipFrameTicks;
    uint16_t version = 0;
    has_color_views_ = has_color_exposure_ &&
                       ReadChip(kChipVersion, version) &&
                       version == kChipVersionKinect &&
                       WriteColorView(ColorView(), true);
    view_on_chip_known_ = has_color_views_;
    running_ = true;
    if (!end_signals_) {
      end_signals_ = EndSignals::Add([this] { LeaveStopped(); });
    }
    if (!StartStream(depth_, kDepthEndpoint, kDepthPacketSize, kDepthFlagBase,
                     kDepthFrameBytes, std::move(depth_callback))) {
      XELOGW("Kinect: couldn't start reading the depth stream");
      running_ = false;
      return false;
    }
    if (color_configured &&
        StartStream(color_, kColorEndpoint, kColorPacketSize, kColorFlagBase,
                    kColorFrameBytes, std::move(color_callback))) {
      color_streaming_ = true;
    } else if (color_callback) {
      XELOGW("Kinect: couldn't start the color stream");
    }
    event_thread_ = std::thread([this]() {
      while (running_ || active_transfers_ > 0) {
        timeval timeout = {0, 100000};
        usb_.libusb_handle_events_timeout_completed(context_, &timeout,
                                                    nullptr);
      }
    });
    if (has_color_exposure_) {
      exposure_thread_ = std::thread([this]() { ExposureMain(); });
    }
    XELOGI("Kinect: depth{} stream started{}",
           color_streaming_ ? " and color" : "",
           color_streaming_ && has_color_views_
               ? ", with full detail color views"
               : "");
    return true;
  }

  bool HasColorViews() const override { return has_color_views_; }

  void SetColorView(const ColorView& view) override {
    std::lock_guard<std::mutex> lock(exposure_mutex_);
    if (!has_color_views_) {
      return;
    }
    ColorView wanted = view;
    if (view.full_detail) {
      wanted.x = std::clamp(view.x, 0, kMaxColorViewX) & ~1;
      wanted.y = std::clamp(view.y, 0, kMaxColorViewY) & ~1;
    } else {
      wanted = ColorView();
    }
    if (wanted == view_wanted_) {
      return;
    }
    view_wanted_ = wanted;
    view_changed_ = true;
    exposure_wake_.notify_all();
  }

  bool IsColorViewPending() const override {
    std::lock_guard<std::mutex> lock(exposure_mutex_);
    return has_color_views_ &&
           (view_changed_ || view_pending_ || view_frame_ != view_wanted_);
  }

  ColorView GetColorFrameView() const override { return view_frame_; }

  bool GetColorExposure(ColorExposure& exposure) const override {
    std::lock_guard<std::mutex> lock(exposure_mutex_);
    if (!has_color_exposure_) {
      return false;
    }
    exposure = exposure_now_;
    return true;
  }

  bool SetColorExposure(const ColorExposure* exposure) override {
    std::lock_guard<std::mutex> lock(exposure_mutex_);
    if (!has_color_exposure_) {
      return false;
    }
    const ColorExposure wanted = exposure ? *exposure : ColorExposure();
    if (exposure_wanted_manual_ == (exposure != nullptr) &&
        !std::memcmp(&wanted, &exposure_wanted_, sizeof(wanted))) {
      return true;
    }
    exposure_wanted_ = wanted;
    exposure_wanted_manual_ = exposure != nullptr;
    exposure_changed_ = true;
    exposure_frames_left_ = kFramesToExposure;
    exposure_wake_.notify_all();
    return true;
  }

  bool IsColorExposurePending() const override {
    return exposure_changed_ || exposure_sending_ || exposure_frames_left_ > 0;
  }

  float GetColorGainLeft() const override { return exposure_gain_left_; }

  bool SetColorMetering(const float window[4]) override {
    std::lock_guard<std::mutex> lock(exposure_mutex_);
    if (!has_color_exposure_) {
      return false;
    }
    // With kinect_mirror the camera mirrors color after the chip has made it
    // (taken to be so: the mirroring is the camera's register 0x47, not the
    // chip's), so a window the title sees on the left is on the chip's right.
    const float left =
        cvars::kinect_mirror ? 1.0f - window[0] - window[2] : window[0];
    const uint16_t wanted[2] = {FractionsToMetering(left, window[2]),
                                FractionsToMetering(window[1], window[3])};
    if (!std::memcmp(wanted, metering_wanted_, sizeof(wanted))) {
      return true;
    }
    std::memcpy(metering_wanted_, wanted, sizeof(wanted));
    metering_changed_ = true;
    exposure_wake_.notify_all();
    return true;
  }

  bool GetColorMetering(float window[4]) const override {
    std::lock_guard<std::mutex> lock(exposure_mutex_);
    if (!has_color_exposure_) {
      return false;
    }
    for (int i = 0; i < 2; ++i) {
      const int start = metering_now_[i] & 0xFF;
      const int end = metering_now_[i] >> 8;
      window[i] = start / 128.0f;
      window[2 + i] = std::max(end - start, 0) / 128.0f;
    }
    if (cvars::kinect_mirror) {
      window[0] = 1.0f - window[0] - window[2];
    }
    return true;
  }

  bool IsColorStreaming() const override { return color_streaming_; }

  void Stop() override {
    if (!running_.exchange(false)) {
      return;
    }
    {
      std::lock_guard<std::mutex> lock(exposure_mutex_);
      exposure_wake_.notify_all();
    }
    if (exposure_thread_.joinable()) {
      exposure_thread_.join();
    }
    for (Stream* stream : {&depth_, &color_}) {
      for (libusb_transfer* transfer : stream->transfers) {
        usb_.libusb_cancel_transfer(transfer);
      }
    }
    if (event_thread_.joinable()) {
      event_thread_.join();
    }
    if (has_color_exposure_ || has_chip_start_) {
      LogChipStartSettings();
    }
    if (has_color_exposure_) {
      PutBackChip();
    }
    for (Stream* stream : {&depth_, &color_}) {
      for (libusb_transfer* transfer : stream->transfers) {
        usb_.libusb_free_transfer(transfer);
      }
      stream->transfers.clear();
      stream->buffers.clear();
    }
    WriteRegister(0x06, 0x00);
    if (color_streaming_) {
      WriteRegister(0x05, 0x00);
      color_streaming_ = false;
    }
  }

  // The sensor as Stop leaves it, with both streams and the projector off, for
  // a process that's ending without one: nothing of ours is waited for.
  void LeaveStopped() {
    if (!running_) {
      return;
    }
    // The process is ending without a Shutdown, which would log this.
    LogKinectRequestSummary();
    // Nothing else may talk to the camera meanwhile: the exposure thread
    // finishes what it's sending, and sends nothing more.
    if (has_color_exposure_) {
      std::unique_lock<std::mutex> lock(exposure_mutex_);
      exposure_leaving_ = true;
      exposure_wake_.notify_all();
      exposure_wake_.wait_for(lock, std::chrono::milliseconds(500),
                              [this]() { return !exposure_busy_; });
    }
    WriteRegister(0x06, 0x00);
    if (color_streaming_) {
      WriteRegister(0x05, 0x00);
    }
    if (has_color_exposure_ || has_chip_start_) {
      LogChipStartSettings();
    }
    if (has_color_exposure_) {
      PutBackChip();
    }
  }

 private:
  // A camera command: a "GM" header, then the payload, answered by an "RB"
  // header and the reply.
  int SendCommand(uint16_t command, const uint8_t* payload,
                  uint16_t payload_size, uint8_t* reply, int reply_capacity) {
    uint8_t out[8 + 0x200];
    if (payload_size > sizeof(out) - 8) {
      return LIBUSB_ERROR_INVALID_PARAM;
    }
    out[0] = 'G';
    out[1] = 'M';
    StoreLe16(out + 2, payload_size / 2);
    StoreLe16(out + 4, command);
    StoreLe16(out + 6, tag_);
    std::memcpy(out + 8, payload, payload_size);
    int result = usb_.libusb_control_transfer(handle_, 0x40, 0, 0, 0, out,
                                              uint16_t(8 + payload_size),
                                              kControlTimeoutMs);
    if (result < 0) {
      return result;
    }
    const uint16_t tag = tag_++;
    uint8_t in[0x200];
    int length = 0;
    for (int attempt = 0; attempt < 100; ++attempt) {
      length = usb_.libusb_control_transfer(handle_, 0xC0, 0, 0, 0, in,
                                            sizeof(in), kControlTimeoutMs);
      if (length < 0) {
        return length;
      }
      if (length >= 8 && in[0] == 'R' && in[1] == 'B' &&
          LoadLe16(in + 4) == command && LoadLe16(in + 6) == tag) {
        break;
      }
      // Nothing yet, or a reply left unread by an earlier session.
      length = 0;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (length < 8) {
      return LIBUSB_ERROR_TIMEOUT;
    }
    const int reply_size = length - 8;
    std::memcpy(reply, in + 8, std::min(reply_size, reply_capacity));
    return reply_size;
  }

  // A command that only reads, tried again if not answered in full: a status,
  // then what's asked for.
  bool ReadReply(uint16_t command, const uint8_t* payload,
                 uint16_t payload_size, uint8_t* reply, int reply_size) {
    int result = 0;
    for (int attempt = 0; attempt < 4; ++attempt) {
      result = SendCommand(command, payload, payload_size, reply, reply_size);
      if (result >= reply_size && !LoadLe16(reply)) {
        return true;
      }
      if (result == LIBUSB_ERROR_NO_DEVICE) {
        break;
      }
    }
    XELOGW("Kinect: the camera didn't answer command {:02X} ({}, {})", command,
           result, result >= 2 ? LoadLe16(reply) : 0);
    return false;
  }

  bool ReadParameter(uint16_t parameter, uint8_t* reply, int reply_size) {
    // As the Windows driver asks: the parameter, 0, 640x480, 30 fps, 0.
    uint8_t payload[10] = {};
    StoreLe16(payload, parameter);
    StoreLe16(payload + 4, 1);
    StoreLe16(payload + 6, 30);
    return ReadReply(kCommandGetParameter, payload, sizeof(payload), reply,
                     reply_size);
  }

  static float LoadLeFloat(const uint8_t* p) {
    const uint32_t bits = LoadLe32(p);
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
  }

  void ReadCalibration() {
    KinectCalibration c;
    uint8_t reply[kFixedParametersDistances + 16];
    const uint8_t none[2] = {};
    if (!ReadReply(kCommandGetFixedParameters, none, sizeof(none), reply,
                   sizeof(reply))) {
      return;
    }
    const uint8_t* distances = reply + kFixedParametersDistances;
    c.emitter_distance = LoadLeFloat(distances);
    c.color_distance = LoadLeFloat(distances + 4);
    c.reference_distance = LoadLeFloat(distances + 8);
    c.reference_pixel_size = LoadLeFloat(distances + 12);
    if (!ReadParameter(kParameterConstShift, reply, 4)) {
      return;
    }
    c.const_shift = LoadLe16(reply + 2);
    // Four bytes that aren't used, the scale and the offset.
    if (ReadParameter(kParameterDepthCorrection, reply, 14)) {
      c.depth_scale = LoadLeFloat(reply + 6);
      c.depth_offset = LoadLeFloat(reply + 10);
    }
    ReadFieldCalibration(c);
    uint8_t version[2 + kVersionBytes];
    if (ReadReply(kCommandGetVersion, none, 0, version, sizeof(version))) {
      const uint8_t* v = version + 2;
      c.version_major = v[1];
      c.version_minor = v[0];
      c.version_build = LoadLe16(v + 2);
      c.chip = LoadLe32(v + 4);
      c.fpga = LoadLe16(v + 8);
      std::memcpy(c.dates, v + 12, sizeof(c.dates));
    }
    uint8_t matching[2 + sizeof(c.color_matching)];
    if (ReadParameter(kParameterColorMatching, matching, sizeof(matching))) {
      for (uint32_t i = 0; i < KinectCalibration::kColorMatchingWords; ++i) {
        c.color_matching[i] = LoadLe32(matching + 2 + i * 4);
      }
    }
    // A scale the console takes for a correction that isn't there.
    auto check = [](float& scale, float& offset) {
      if (!(scale >= 0.5f && scale <= 1.5f) || !std::isfinite(offset)) {
        scale = 1.0f;
        offset = 0.0f;
      }
    };
    check(c.depth_scale, c.depth_offset);
    check(c.field_scale, c.field_offset);
    if (!(c.emitter_distance > 0.0f && c.emitter_distance < 100.0f &&
          c.reference_distance > 0.0f && c.reference_distance < 1000.0f &&
          c.reference_pixel_size > 0.0f && c.reference_pixel_size < 10.0f)) {
      XELOGW("Kinect: the camera's calibration makes no sense");
      return;
    }
    calibration_ = c;
    has_calibration_ = true;
    XELOGI(
        "Kinect: calibration: projector {:.2f} cm, color {:.2f} cm, {:.4f} cm "
        "a pixel at {:.1f} cm, shift {}, correction {:.4f} and {:.1f} mm, "
        "calibration card {:.4f} and {:.1f} mm; firmware {}.{}.{}{}",
        c.emitter_distance, c.color_distance, c.reference_pixel_size,
        c.reference_distance, c.const_shift, c.depth_scale, c.depth_offset,
        c.field_scale, c.field_offset, c.version_major, c.version_minor,
        c.version_build,
        c.HasColorMatching() ? "" : ", no matching of color to depth");
  }

  void ReadFieldCalibration(KinectCalibration& c) {
    uint8_t reply[0x200];
    uint8_t file_id[2];
    bool found = false;
    for (uint16_t next = 0; !found && next < 256;) {
      uint8_t payload[2];
      StoreLe16(payload, next);
      const int result = SendCommand(kCommandListFiles, payload,
                                     sizeof(payload), reply, sizeof(reply));
      const int entries = result >= 2 ? (result - 2) / kFileEntryBytes : 0;
      if (entries <= 0) {
        return;
      }
      for (int i = 0; i < entries && !found; ++i) {
        const uint8_t* entry = reply + 2 + i * kFileEntryBytes;
        if (LoadLe32(entry + 8) == kFieldCalibrationFlashOffset) {
          std::memcpy(file_id, entry, sizeof(file_id));
          found = true;
        }
      }
      next = uint16_t(next + entries);
    }
    if (!found) {
      return;
    }
    // The file, from its start.
    uint8_t payload[6] = {file_id[0], file_id[1]};
    const int result = SendCommand(kCommandReadFile, payload, sizeof(payload),
                                   reply, sizeof(reply));
    if (result < 2 + kFieldCalibrationBytes) {
      return;
    }
    // Big-endian, as the console stores them, after eight bytes.
    auto load = [&reply](int offset) {
      return xe::load_and_swap<float>(reply + 2 + offset);
    };
    c.field_scale = load(8);
    c.field_offset = load(12);
  }

  // Now and then the camera doesn't answer a command (at the first depth or
  // color setting, which left that stream off for the whole session), so a
  // write is tried again. Writing a register twice is harmless, and a late
  // reply to the first try has an older tag, which SendCommand skips.
  bool WriteRegister(uint16_t reg, uint16_t value) {
    uint8_t payload[4];
    StoreLe16(payload, reg);
    StoreLe16(payload + 2, value);
    uint8_t reply[4];
    int result = 0;
    for (int attempt = 0; attempt < 4; ++attempt) {
      if (attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      }
      result =
          SendCommand(0x03, payload, sizeof(payload), reply, sizeof(reply));
      if (result >= 0) {
        if (attempt) {
          XELOGI("Kinect: writing camera register {:04X} took {} tries", reg,
                 attempt + 1);
        }
        return true;
      }
      if (result == LIBUSB_ERROR_NO_DEVICE) {
        break;
      }
    }
    XELOGW("Kinect: writing camera register {:04X} failed: {}", reg,
           usb_.libusb_error_name(result));
    return false;
  }

  bool ReadChip(uint16_t reg, uint16_t& value) {
    uint8_t payload[6] = {1};
    StoreLe16(payload + 2, reg);
    uint8_t reply[6] = {};
    for (int attempt = 0; attempt < 4; ++attempt) {
      if (SendCommand(kCommandSensorChip, payload, sizeof(payload), reply,
                      sizeof(reply)) >= int(sizeof(reply))) {
        value = LoadLe16(reply + 4);
        return true;
      }
    }
    return false;
  }

  bool WriteChip(uint16_t reg, uint16_t value) {
    uint8_t payload[6] = {1};
    StoreLe16(payload + 2, reg | kChipWrite);
    StoreLe16(payload + 4, value);
    uint8_t reply[6] = {};
    for (int attempt = 0; attempt < 4; ++attempt) {
      if (SendCommand(kCommandSensorChip, payload, sizeof(payload), reply,
                      sizeof(reply)) >= 0) {
        if (attempt) {
          XELOGI("Kinect: color sensor register {:03X} written at try {}", reg,
                 attempt + 1);
        }
        return true;
      }
    }
    XELOGW("Kinect: writing color sensor register {:03X} failed", reg);
    return false;
  }

  // The shutter and gains the chip exposes with, as it reads them.
  bool ReadChipExposure(ColorExposure& exposure,
                        uint16_t values[xe::countof(kChipExposure)]) {
    for (size_t i = 0; i < xe::countof(kChipExposure); ++i) {
      if (!ReadChip(kChipExposure[i], values[i])) {
        return false;
      }
    }
    exposure.time_ms = values[0] * kShutterUnitMs;
    exposure.gains[0] = ChipGainToFloat(values[3]);
    exposure.gains[1] = ChipGainToFloat(values[1]);
    exposure.gains[2] = ChipGainToFloat(values[2]);
    return values[0] && exposure.gains[0] && exposure.gains[1] &&
           exposure.gains[2];
  }

  // The shutter and gains the chip's own exposure has chosen.
  bool ReadOwnExposure() {
    ColorExposure exposure;
    uint16_t values[xe::countof(kChipExposure)];
    if (!ReadChipExposure(exposure, values)) {
      return false;
    }
    std::lock_guard<std::mutex> lock(exposure_mutex_);
    exposure_own_ = exposure_now_ = exposure;
    return true;
  }

  // As color starts: whether the chip's exposure can be set, and the console's
  // settings for its own. What the chip had is kept, to be put back when the
  // sensor stops, so whatever uses the sensor next finds it as it was.
  void SetUpColorExposure() {
    chip_found_read_ = false;
    ColorExposure own;
    if (!ReadChipExposure(own, chip_found_exposure_)) {
      XELOGW("Kinect: the color sensor's exposure can't be read");
      return;
    }
    {
      std::lock_guard<std::mutex> lock(exposure_mutex_);
      exposure_own_ = exposure_now_ = own;
    }
    for (size_t i = 0; i < xe::countof(kChipConsoleSettings); ++i) {
      if (!ReadChip(kChipConsoleSettings[i][0], chip_found_settings_[i])) {
        XELOGW("Kinect: the color sensor's exposure settings can't be read");
        return;
      }
    }
    chip_found_read_ = true;
    for (const auto& setting : kChipConsoleSettings) {
      if (!WriteChip(setting[0], setting[1])) {
        PutBackChip();
        return;
      }
    }
    {
      std::lock_guard<std::mutex> lock(exposure_mutex_);
      for (int i = 0; i < 2; ++i) {
        const uint16_t reg = i ? kChipMeteringY : kChipMeteringX;
        for (const auto& setting : kChipConsoleSettings) {
          if (setting[0] == reg) {
            metering_wanted_[i] = metering_now_[i] = setting[1];
          }
        }
      }
    }
    has_color_exposure_ = true;
    XELOGI(
        "Kinect: color exposure as titles ask; the sensor's own is {:.1f} ms, "
        "gains {:.2f} {:.2f} {:.2f}",
        exposure_own_.time_ms, exposure_own_.gains[0], exposure_own_.gains[1],
        exposure_own_.gains[2]);
    LogChipSettings();
  }

  // Without the console's exposure: the read mode its driver writes at every
  // color start. Nothing is put back when the sensor stops.
  void SetUpColorChip() {
    for (size_t i = 0; i < xe::countof(kChipConsoleSettings); ++i) {
      // Not read again if SetUpColorExposure read it and then failed, as it may
      // have written it by then.
      if (IsChipStartSetting(kChipConsoleSettings[i][0]) && !chip_found_read_ &&
          !ReadChip(kChipConsoleSettings[i][0], chip_found_settings_[i])) {
        XELOGW("Kinect: the color sensor's settings can't be read");
        return;
      }
    }
    has_chip_start_ = true;
    std::string set;
    for (size_t i = 0; i < xe::countof(kChipConsoleSettings); ++i) {
      const uint16_t reg = kChipConsoleSettings[i][0];
      if (!IsChipStartSetting(reg)) {
        continue;
      }
      uint16_t value = 0;
      if (!WriteChip(reg, kChipConsoleSettings[i][1])) {
        set += fmt::format(" {:03X} not written", reg);
      } else if (!ReadChip(reg, value)) {
        set += fmt::format(" {:03X} unread", reg);
      } else {
        set += fmt::format(" {:03X}={:04X} (held {:04X})", reg, value,
                           chip_found_settings_[i]);
      }
    }
    XELOGI("Kinect: color sensor started as the console's driver does it:{}",
           set);
  }

  // What the start settings read as the sensor stops, before anything is put
  // back: whether they lasted the session.
  void LogChipStartSettings() {
    uint16_t read_mode = 0, mode = 0;
    if (ReadChip(kChipReadModeA, read_mode) && ReadChip(kChipMode, mode)) {
      XELOGI("Kinect: color sensor as it stops: 021={:04X} 106={:04X}",
             read_mode, mode);
    }
  }

  // The console's settings as the chip reads them back, and what it held
  // before: a setting the chip doesn't keep shows here.
  void LogChipSettings() {
    std::string differ;
    size_t kept = 0;
    for (size_t i = 0; i < xe::countof(kChipConsoleSettings); ++i) {
      const uint16_t reg = kChipConsoleSettings[i][0];
      const uint16_t wanted = kChipConsoleSettings[i][1];
      uint16_t value = 0;
      if (!ReadChip(reg, value)) {
        differ += fmt::format(", {:03X} unread", reg);
      } else if (value != wanted) {
        differ +=
            fmt::format(", {:03X} reads {:04X} for {:04X}", reg, value, wanted);
      } else {
        ++kept;
      }
    }
    std::string found;
    for (size_t i = 0; i < xe::countof(kChipConsoleSettings); ++i) {
      found += fmt::format("{}{:03X}={:04X}", i ? " " : "",
                           kChipConsoleSettings[i][0], chip_found_settings_[i]);
    }
    XELOGI(
        "Kinect: color sensor set up as the console's driver does it: {} of {} "
        "settings read back as written{}; it held {}",
        kept, xe::countof(kChipConsoleSettings), differ, found);
  }

  // The chip as SetUpColorExposure found it.
  void PutBackChip() {
    WriteChip(kChipSync, kChipSyncStock | kChipSyncHold);
    for (size_t i = 0; i < xe::countof(kChipExposure); ++i) {
      WriteChip(kChipExposure[i], chip_found_exposure_[i]);
    }
    WriteChip(kChipSync, kChipSyncStock);
    for (size_t i = 0; i < xe::countof(kChipConsoleSettings); ++i) {
      if (kChipConsoleSettings[i][0] != kChipReadModeA) {
        WriteChip(kChipConsoleSettings[i][0], chip_found_settings_[i]);
      }
    }
    exposure_manual_ = false;
    exposure_gain_left_ = 1.0f;
    if (has_color_views_) {
      WriteColorView(ColorView(), true);
    }
  }

  // Has the chip read what the view shows, setting all of it or only where it
  // is. The chip's sync hold keeps the change from taking effect halfway
  // through a frame.
  bool WriteColorView(const ColorView& view, bool all) {
    const uint16_t rows = view.full_detail ? kChipViewRows : kChipRows;
    const uint16_t columns =
        view.full_detail ? uint16_t(kColorWidth) : kChipColumns;
    const uint16_t read_mode =
        view.full_detail ? kChipReadModeFullDetail : kChipReadModeHalfDetail;
    // With kinect_mirror the camera mirrors the picture the chip makes, so the
    // left of the one titles see is the chip's right.
    const int32_t x = view.full_detail && cvars::kinect_mirror
                          ? kFullDetailWidth - int32_t(kColorWidth) - view.x
                          : view.x;
    const bool written =
        WriteChip(kChipSync, kChipSyncStock | kChipSyncHold) &&
        WriteChip(kChipRowStart, uint16_t(kChipFirstRow + view.y)) &&
        WriteChip(kChipColumnStart, uint16_t(kChipFirstColumn + x)) &&
        (!all || (WriteChip(kChipReadModeA, read_mode) &&
                  WriteChip(kChipWindowHeight, rows) &&
                  WriteChip(kChipWindowWidth, columns) &&
                  WriteChip(kChipReducerXZoom, columns) &&
                  WriteChip(kChipReducerYZoom, rows)));
    // Released whatever happened, so the chip isn't left holding.
    return WriteChip(kChipSync, kChipSyncStock) && written;
  }

  // On the exposure's thread, with its lock held: sends the view last asked
  // for, the lock let go meanwhile.
  void SendColorView(std::unique_lock<std::mutex>& lock) {
    const ColorView view = view_wanted_;
    const bool all = !view_on_chip_known_ ||
                     view.full_detail != view_chip_.full_detail;
    view_changed_ = false;
    lock.unlock();
    const bool written = WriteColorView(view, all);
    lock.lock();
    if (written) {
      view_chip_ = view;
      view_on_chip_known_ = true;
      view_on_chip_ = view.full_detail;
      view_pending_ = true;
      view_change_time_ = std::chrono::steady_clock::now();
      if (view_log_count_++ < 20 || !(view_log_count_ % 500)) {
        XELOGI("Kinect: color view {}", view.full_detail
                                            ? fmt::format("at full detail, "
                                                          "{}, {}",
                                                          view.x, view.y)
                                            : std::string("whole"));
      }
      return;
    }
    // The whole picture again, if the chip takes that.
    view_on_chip_known_ = false;
    view_wanted_ = ColorView();
    if (has_color_views_.exchange(false)) {
      XELOGW(
          "Kinect: the color sensor doesn't take its view, going back to the "
          "whole picture");
      lock.unlock();
      const bool whole = WriteColorView(ColorView(), true);
      lock.lock();
      view_chip_ = ColorView();
      view_on_chip_known_ = whole;
      view_on_chip_ = !whole;
      view_pending_ = true;
      view_change_time_ = std::chrono::steady_clock::now();
    }
  }

  // With the exposure's lock held: whether CheckColorAtView is watching the
  // color stream. Not before the stream's first frame: a title may ask for a
  // view while the color stream is still starting, which can take seconds.
  bool IsColorWatched() const {
    return has_color_views_ && (view_on_chip_ || view_pending_) &&
           color_streaming_ && color_.frames_delivered;
  }

  // When the last whole color frame came from the sensor (Stream::last_whole).
  std::chrono::steady_clock::time_point LastWholeColorFrame() const {
    return std::chrono::steady_clock::time_point(
        std::chrono::steady_clock::duration(color_.last_whole.load()));
  }

  // With the exposure's lock held: when CheckColorAtView starts color again,
  // if no whole frame has come by then. Counted from last_frame, the last
  // whole frame the sensor sent (LastWholeColorFrame), handed to the title or
  // left out here for its view: a sensor whose frames are only being left out
  // is sending.
  std::chrono::steady_clock::time_point ColorRestartDue(
      std::chrono::steady_clock::time_point last_frame) const {
    auto since = std::max(view_change_time_, last_frame);
    // A long exposure slows the stream by itself.
    auto limit = std::max(kChipViewNoFrameLimit,
                          std::chrono::milliseconds(std::lround(
                              3.0f * std::max(exposure_now_.time_ms, 0.0f))));
    // And no less than kChipSlowNoFrameFrames frames as long as they are now.
    limit = std::max(limit, std::chrono::milliseconds(std::lround(
                                kChipSlowNoFrameFrames * FrameStretch() *
                                float(kChipFrameTicks) / 60000.0f)));
    // No whole frame yet since color was started again. Not by
    // color_restarted_: a frame from before that ends while color is being
    // started clears it.
    if (last_frame < color_restart_time_) {
      since = std::max(since, color_restart_time_);
      limit = std::max(limit, kChipRestartNoFrameLimit);
    }
    return since + limit;
  }

  // With the exposure's lock held: how long ExposureMain waits with nothing
  // asked of it, which is to the end of its quiet second, or less if
  // CheckColorAtView would start color again before that. A title's identity
  // runtime waits at most one second for the color frames of each picture it
  // takes of a face, and gives the player up when it runs out (the console's
  // Kinect ID setup then shows its failure page), so a stop found only at the
  // next full second is found too late.
  std::chrono::steady_clock::duration ExposureWait(
      std::chrono::steady_clock::time_point quiet_end) const {
    const auto now = std::chrono::steady_clock::now();
    auto end = quiet_end;
    if (IsColorWatched()) {
      // And no longer than the shortest limit. A frame that comes during the
      // wait doesn't end it, and may put a longer limit back to that one (it
      // shows the view, brings the exposure in, or is the first since color
      // was started again): a stop right after it is due sooner than was
      // reckoned here.
      const std::chrono::steady_clock::time_point next_look =
          now + kChipViewNoFrameLimit;
      end = std::min({end, ColorRestartDue(LastWholeColorFrame()), next_look});
    }
    // No shorter, so that an end a moment too soon can't make a busy loop.
    return std::max<std::chrono::steady_clock::duration>(
        end - now, std::chrono::milliseconds(10));
  }

  // On the exposure's thread, with its lock held. A sensor that stops sending
  // whole color frames as it changes its view would leave titles without color
  // until the camera is opened again, and no later view would be sent, each
  // waiting for a frame. An exposure written during the change does that, which
  // ExposureMain leaves for later, so this is for a stop with another cause.
  // The color stream is started again with the view the chip was last told to
  // read, so the picture stays as sharp, as often as it takes. The log says
  // what the color stream did.
  void CheckColorAtView(std::unique_lock<std::mutex>& lock) {
    if (!IsColorWatched()) {
      return;
    }
    const auto now = std::chrono::steady_clock::now();
    // Read once, so that the log gives the gap this was decided on.
    const auto last_frame = LastWholeColorFrame();
    if (now < ColorRestartDue(last_frame)) {
      return;
    }
    const uint32_t count = ++color_restart_count_;
    if (count <= 20 || !(count % 100)) {
      XELOGW(
          "Kinect: no color frame for {} ms {}, starting color again (time {} "
          "this session). Color since the start: {} packets, {} frames ended, "
          "{} handed over, {} with a packet lost, {} of another size (last {} "
          "bytes), {} not known; {} transfers live, {} couldn't go again",
          std::chrono::duration_cast<std::chrono::milliseconds>(now -
                                                                last_frame)
              .count(),
          view_on_chip_ ? "at a full detail view" : "back at the whole picture",
          count, color_.packets.load(), color_.frames_ended.load(),
          color_.frames_delivered.load(), color_.frames_lost_packet.load(),
          color_.frames_wrong_size.load(), color_.last_wrong_size.load(),
          color_.frames_view_unknown.load(), color_.live_transfers.load(),
          color_.resubmit_failures.load());
    }
    const ColorView view = view_chip_;
    // Until a frame shows it, or for another try.
    color_restarted_ = true;
    view_pending_ = true;
    view_change_time_ = now;
    exposure_busy_ = true;
    lock.unlock();
    // The view is written while the stream is off, so that nothing is written
    // to the chip as it makes its first frame.
    const bool off = WriteRegister(0x05, 0x00);
    const bool written = WriteColorView(view, true);
    const bool restarted = WriteRegister(0x05, 0x01) && off;
    if (!restarted || !written) {
      XELOGW("Kinect: the color stream couldn't be started again");
    }
    lock.lock();
    // Its time for a first frame runs from here, however long the writes took.
    color_restart_time_ = std::chrono::steady_clock::now();
    exposure_busy_ = false;
    exposure_wake_.notify_all();
  }

  // With the exposure's lock held: how many times longer than at 30 frames a
  // second the color frames are, by the last one before the view changed or
  // the exposure last sent, whichever is longer. The chip keeps a long
  // exposure for some frames after it's told to go back to its own, and frames
  // sent before a longer one don't show it yet.
  float FrameStretch() const {
    const float by_frames = float(color_frame_ticks_) / kChipFrameTicks;
    const float by_exposure =
        exposure_now_.time_ms * 60000.0f / float(kChipFrameTicks);
    return std::clamp(std::max(by_frames, by_exposure), 1.0f, 4.0f);
  }

  // On the thread handling the color stream's events: finds what a frame that
  // has arrived shows. False if that isn't known, for one to be left out.
  bool UpdateColorFrameView(std::chrono::steady_clock::time_point begin,
                            uint32_t timestamp) {
    std::lock_guard<std::mutex> lock(exposure_mutex_);
    const uint32_t ticks = timestamp - last_color_timestamp_;
    last_color_timestamp_ = timestamp;
    if (!view_pending_) {
      color_frame_ticks_ = ticks;
      return true;
    }
    // At 10 frames a second every frame comes later than one left out does at
    // 30: taken for the new view too soon, the exposure would be written while
    // the view comes in, which can stop color (ExposureMain).
    const float stretch = FrameStretch();
    if ((begin > view_change_time_ + kChipViewMinDelay &&
         float(ticks) > kChipSkippedFrameTicks * stretch) ||
        begin > view_change_time_ +
                    std::chrono::milliseconds(std::lround(
                        float(kChipViewMaxDelay.count()) * stretch))) {
      view_pending_ = false;
      view_frame_ = view_chip_;
      exposure_wake_.notify_all();
      return true;
    }
    // From before the change, unless it began after the change was written
    // with no frame left out yet: then it may be either.
    return begin < view_change_time_ + kChipViewMinDelay;
  }

  // Back to the chip's own exposure, with the console's settings for it.
  void RestoreOwnExposure() {
    for (const auto& setting : kChipConsoleSettings) {
      if (setting[0] == kChipMode || setting[0] == kChipExposureLimits) {
        WriteChip(setting[0], setting[1]);
      }
    }
    exposure_manual_ = false;
    exposure_gain_left_ = 1.0f;
  }

  void SendColorExposure(const ColorExposure* wanted) {
    if (!wanted) {
      if (exposure_manual_) {
        RestoreOwnExposure();
        ColorExposure own;
        {
          std::lock_guard<std::mutex> lock(exposure_mutex_);
          own = exposure_now_ = exposure_own_;
        }
        LogColorExposure("own again", own, 1.0f);
      }
      return;
    }
    if (!exposure_manual_) {
      ReadOwnExposure();
    }
    ColorExposure exposure = *wanted;
    if (!(exposure.time_ms > 0.0f)) {
      exposure.time_ms = exposure_own_.time_ms;
    }
    if (!(exposure.gains[1] > 0.0f)) {
      exposure.gains[1] = exposure_own_.gains[1];
    }
    for (float& gain : exposure.gains) {
      if (!(gain > 0.0f)) {
        gain = exposure.gains[1] * exposure_own_.gains[&gain - exposure.gains] /
               exposure_own_.gains[1];
      }
    }
    // A time longer than a frame slows the color stream to fit it, as the
    // chip does by itself. What the gains can't reach is left to multiply all
    // colors by, so they keep their balance.
    const uint16_t shutter = uint16_t(std::clamp(
        std::lround(exposure.time_ms / kShutterUnitMs), 1l, long(kMaxShutter)));
    const float scale = exposure.time_ms / (shutter * kShutterUnitMs);
    const float largest =
        scale *
        std::max({exposure.gains[0], exposure.gains[1], exposure.gains[2]});
    const float left = std::max(largest / kMaxChipGain, 1.0f);
    auto chip_gain = [&](int color) {
      return FloatToChipGain(exposure.gains[color] * scale / left);
    };
    WriteChip(kChipSync, kChipSyncStock | kChipSyncHold);
    // The chip's own white balance goes off with its own exposure. Left on at a
    // full detail view, the chip had its own shutter and gains back within a
    // second after 10 of 10 changes to 66.7 ms, and after none of 9 with it
    // off (measured on a Kinect for Xbox 360, model 1414). A title's three
    // gains are the white balance then. Not known: what the console's driver
    // leaves in the mode for an exposure set by hand.
    WriteChip(kChipMode, kChipConsoleMode & ~(kChipModeAutoExposure |
                                              kChipModeAutoWhiteBalance));
    exposure_manual_ = true;
    WriteChip(kChipShutter, shutter);
    WriteChip(kChipGreen1Gain, chip_gain(1));
    WriteChip(kChipBlueGain, chip_gain(2));
    WriteChip(kChipRedGain, chip_gain(0));
    WriteChip(kChipGreen2Gain, chip_gain(1));
    WriteChip(kChipSync, kChipSyncStock);
    exposure_gain_left_ = left;
    {
      std::lock_guard<std::mutex> lock(exposure_mutex_);
      exposure_now_ = exposure;
    }
    LogColorExposure("set", exposure, left);
  }

  // A title's metering window, with the first changes and every hundredth
  // logged as the chip reads them back.
  void SendColorMetering(const uint16_t wanted[2]) {
    WriteChip(kChipMeteringX, wanted[0]);
    WriteChip(kChipMeteringY, wanted[1]);
    uint16_t read[2] = {};
    const bool was_read =
        ReadChip(kChipMeteringX, read[0]) && ReadChip(kChipMeteringY, read[1]);
    {
      std::lock_guard<std::mutex> lock(exposure_mutex_);
      std::memcpy(metering_now_, was_read ? read : wanted, sizeof(read));
    }
    const uint32_t count = metering_log_count_++;
    if (count >= 40 && count % 100) {
      return;
    }
    XELOGI(
        "Kinect: color metering window {:.2f} to {:.2f} across, {:.2f} to "
        "{:.2f} down, set as {:04X} {:04X}; the sensor reads {}",
        (wanted[0] & 0xFF) / 128.0f, (wanted[0] >> 8) / 128.0f,
        (wanted[1] & 0xFF) / 128.0f, (wanted[1] >> 8) / 128.0f, wanted[0],
        wanted[1],
        was_read ? fmt::format("{:04X} {:04X}", read[0], read[1])
                 : std::string("nothing"));
  }

  // The first changes and every hundredth, with what the chip reads back.
  void LogColorExposure(const char* what, const ColorExposure& exposure,
                        float left) {
    const uint32_t count = exposure_log_count_++;
    if (count >= 40 && count % 100) {
      return;
    }
    ColorExposure chip;
    uint16_t values[xe::countof(kChipExposure)];
    const bool read = ReadChipExposure(chip, values);
    XELOGI(
        "Kinect: color {} {:.1f} ms, gains {:.2f} {:.2f} {:.2f}, {:.2f} left; "
        "the sensor reads {}",
        what, exposure.time_ms, exposure.gains[0], exposure.gains[1],
        exposure.gains[2], left,
        read
            ? fmt::format("{:.1f} ms, gains {:.2f} {:.2f} {:.2f}", chip.time_ms,
                          chip.gains[0], chip.gains[1], chip.gains[2])
            : std::string("nothing"));
  }

  // Sends the exposure changes, on a thread of its own: with the streams
  // running, a command may run their callbacks on the thread sending it,
  // which mustn't hold a lock they take.
  void ExposureMain() {
    std::unique_lock<std::mutex> lock(exposure_mutex_);
    while (true) {
      // A second with nothing asked, after which the chip's own exposure is
      // read again. The wait ends sooner each time CheckColorAtView would
      // start color again, so that a stop is found when its limit is due and
      // not up to a second later, and then goes on to the second's end.
      const auto quiet_end =
          std::chrono::steady_clock::now() + std::chrono::seconds(1);
      const uint32_t restarts = color_restart_count_;
      bool woken;
      do {
        woken =
            exposure_wake_.wait_for(lock, ExposureWait(quiet_end), [this]() {
              // Nothing else is written to the chip while a new view is on
              // its way, though titles ask a view and an exposure in one
              // 0x23: the exposure written right after a full detail view
              // left the sensor sending no color at all after 16 of 20
              // changes, and after none of 20 when it waited for a frame
              // showing the view (measured on a Kinect for Xbox 360, model
              // 1414).
              return !running_ || exposure_leaving_ ||
                     (!view_pending_ && (exposure_changed_ ||
                                         metering_changed_ || view_changed_));
            });
        if (!running_ || exposure_leaving_) {
          return;
        }
        CheckColorAtView(lock);
      } while (!woken && color_restart_count_ == restarts &&
               std::chrono::steady_clock::now() < quiet_end);
      if (!woken) {
        // The light may have changed. Not right after color was started
        // again, when a view is on its way.
        if (!exposure_manual_ && !view_pending_) {
          exposure_busy_ = true;
          lock.unlock();
          ReadOwnExposure();
          lock.lock();
          exposure_busy_ = false;
          exposure_wake_.notify_all();
        }
        continue;
      }
      if (view_pending_) {
        // CheckColorAtView has just started color again: as with a new view,
        // nothing is written to the chip until a frame shows it. What was
        // asked for stays asked, and is sent then.
        continue;
      }
      // A view at a time: the next once frames show the one before.
      if (view_changed_ && !view_pending_) {
        exposure_busy_ = true;
        SendColorView(lock);
        exposure_busy_ = false;
        exposure_wake_.notify_all();
        // The exposure and metering once frames show the view.
        continue;
      }
      if (metering_changed_) {
        uint16_t metering[2];
        std::memcpy(metering, metering_wanted_, sizeof(metering));
        metering_changed_ = false;
        exposure_busy_ = true;
        lock.unlock();
        SendColorMetering(metering);
        lock.lock();
        exposure_busy_ = false;
        exposure_wake_.notify_all();
        if (!exposure_changed_) {
          continue;
        }
      }
      const ColorExposure wanted = exposure_wanted_;
      const bool manual = exposure_wanted_manual_;
      // Another may be asked for while this one is sent.
      exposure_sending_ = exposure_busy_ = true;
      exposure_changed_ = false;
      lock.unlock();
      SendColorExposure(manual ? &wanted : nullptr);
      lock.lock();
      exposure_frames_left_ = kFramesToExposure;
      exposure_sending_ = exposure_busy_ = false;
      exposure_wake_.notify_all();
    }
  }

  struct Stream {
    KinectCameraLinux* camera = nullptr;
    uint8_t flag_base = 0;
    FrameCallback callback;
    std::vector<libusb_transfer*> transfers;
    std::vector<std::vector<uint8_t>> buffers;
    // Touched only by whichever thread is handling libusb's events, one at a
    // time: the event thread, or one sending a command.
    std::vector<uint8_t> frame;
    size_t frame_size = 0;
    bool frame_damaged = false;
    bool synced = false;
    uint8_t expected_sequence = 0;
    std::chrono::steady_clock::time_point frame_begin;
    // The bytes a frame brought, kept even past the frame's size.
    size_t frame_bytes_seen = 0;
    // What became of the packets and frames, read on the exposure's thread
    // when the color stream stops: so a log can tell a camera that sends
    // nothing from one whose frames are lost or of another size.
    std::atomic<uint32_t> packets = 0;
    std::atomic<uint32_t> frames_ended = 0;
    std::atomic<uint32_t> frames_delivered = 0;
    std::atomic<uint32_t> frames_lost_packet = 0;
    std::atomic<uint32_t> frames_wrong_size = 0;
    std::atomic<uint32_t> frames_view_unknown = 0;
    std::atomic<size_t> last_wrong_size = 0;
    std::atomic<uint32_t> resubmit_failures = 0;
    std::atomic<int> live_transfers = 0;
    // When the last whole frame came, handed to the title or left out for its
    // view, in steady clock ticks.
    std::atomic<int64_t> last_whole = 0;
  };

  bool StartStream(Stream& stream, unsigned char endpoint, int packet_size,
                   uint8_t flag_base, size_t frame_bytes,
                   FrameCallback callback) {
    stream.camera = this;
    stream.flag_base = flag_base;
    for (std::atomic<uint32_t>* count :
         {&stream.packets, &stream.frames_ended, &stream.frames_delivered,
          &stream.frames_lost_packet, &stream.frames_wrong_size,
          &stream.frames_view_unknown, &stream.resubmit_failures}) {
      *count = 0;
    }
    stream.last_wrong_size = 0;
    stream.live_transfers = 0;
    stream.last_whole = 0;
    stream.callback = std::move(callback);
    stream.frame.resize(frame_bytes);
    int submitted = 0;
    for (int i = 0; i < kTransferCount; ++i) {
      libusb_transfer* transfer =
          usb_.libusb_alloc_transfer(kPacketsPerTransfer);
      if (!transfer) {
        break;
      }
      stream.buffers.emplace_back(packet_size * kPacketsPerTransfer);
      libusb_fill_iso_transfer(transfer, handle_, endpoint,
                               stream.buffers.back().data(),
                               int(stream.buffers.back().size()),
                               kPacketsPerTransfer, OnTransfer, &stream, 0);
      libusb_set_iso_packet_lengths(transfer, packet_size);
      stream.transfers.push_back(transfer);
      if (usb_.libusb_submit_transfer(transfer) == 0) {
        ++active_transfers_;
        ++stream.live_transfers;
        ++submitted;
      }
    }
    return submitted != 0;
  }

  static void LIBUSB_CALL OnTransfer(libusb_transfer* transfer) {
    auto* stream = static_cast<Stream*>(transfer->user_data);
    KinectCameraLinux* self = stream->camera;
    if (transfer->status == LIBUSB_TRANSFER_COMPLETED) {
      for (int i = 0; i < transfer->num_iso_packets; ++i) {
        const libusb_iso_packet_descriptor& packet =
            transfer->iso_packet_desc[i];
        if (packet.status == LIBUSB_TRANSFER_COMPLETED &&
            packet.actual_length) {
          ProcessPacket(*stream,
                        libusb_get_iso_packet_buffer_simple(transfer, i),
                        int(packet.actual_length));
        }
      }
    }
    if (self->running_ && transfer->status != LIBUSB_TRANSFER_CANCELLED &&
        transfer->status != LIBUSB_TRANSFER_NO_DEVICE) {
      const int result = self->usb_.libusb_submit_transfer(transfer);
      if (result == 0) {
        return;
      }
      // The stream has one transfer less from now on, and none at all once
      // every one has failed so.
      if (stream->resubmit_failures++ < 10) {
        XELOGW("Kinect: a {} transfer couldn't be sent again ({}), {} left",
               stream->flag_base == kColorFlagBase ? "color" : "depth",
               result, stream->live_transfers - 1);
      }
    }
    --stream->live_transfers;
    --self->active_transfers_;
  }

  // Reassembles frames, dropping any that lost a packet.
  static void ProcessPacket(Stream& stream, const uint8_t* packet, int length) {
    if (length < 12 || packet[0] != 'R' || packet[1] != 'B') {
      return;
    }
    const uint8_t flag = packet[3];
    const uint8_t sequence = packet[5];
    ++stream.packets;
    if (flag == (stream.flag_base | 0x1)) {
      stream.frame_size = 0;
      stream.frame_bytes_seen = 0;
      stream.frame_damaged = false;
      stream.synced = true;
      stream.frame_begin = std::chrono::steady_clock::now();
    } else if (!stream.synced || (flag != (stream.flag_base | 0x2) &&
                                  flag != (stream.flag_base | 0x5))) {
      return;
    } else if (sequence != stream.expected_sequence) {
      stream.frame_damaged = true;
    }
    stream.expected_sequence = uint8_t(sequence + 1);
    size_t data_size = size_t(length - 12);
    stream.frame_bytes_seen += data_size;
    if (stream.frame_size + data_size > stream.frame.size()) {
      stream.frame_damaged = true;
      data_size = stream.frame.size() - stream.frame_size;
    }
    std::memcpy(stream.frame.data() + stream.frame_size, packet + 12,
                data_size);
    stream.frame_size += data_size;
    if (flag == (stream.flag_base | 0x5)) {
      if (stream.flag_base == kColorFlagBase) {
        std::atomic<int>& left = stream.camera->exposure_frames_left_;
        if (!stream.camera->exposure_changed_ &&
            !stream.camera->exposure_sending_ && left > 0) {
          --left;
        }
      }
      const uint32_t timestamp = LoadLe32(packet + 8);
      if (stream.frame_bytes_seen == stream.frame.size() &&
          !stream.frame_damaged) {
        // Handed over or left out for its view, the sensor is sending. Set
        // before the view is looked at, which may wake the exposure's thread.
        stream.last_whole =
            std::chrono::steady_clock::now().time_since_epoch().count();
      }
      const bool view_known =
          // Also once the chip has refused its views: the change back to the
          // whole picture is then still on its way.
          &stream != &stream.camera->color_ ||
          stream.camera->UpdateColorFrameView(stream.frame_begin, timestamp);
      ++stream.frames_ended;
      if (!view_known) {
        ++stream.frames_view_unknown;
      } else if (stream.frame_bytes_seen != stream.frame.size()) {
        ++stream.frames_wrong_size;
        stream.last_wrong_size = stream.frame_bytes_seen;
      } else if (stream.frame_damaged) {
        ++stream.frames_lost_packet;
      } else {
        if (&stream == &stream.camera->color_ &&
            stream.camera->color_restarted_.exchange(false)) {
          XELOGI("Kinect: color frames again, {}",
                 stream.camera->view_frame_.full_detail ? "at full detail"
                                                        : "the whole picture");
        }
        ++stream.frames_delivered;
        stream.callback(stream.frame.data(), stream.frame_size, timestamp);
      }
      stream.synced = false;
    }
  }

  Libusb usb_;
  libusb_context* context_ = nullptr;
  libusb_device_handle* handle_ = nullptr;
  bool kernel_driver_detached_ = false;
  uint16_t tag_ = 0;
  std::atomic<bool> running_ = false;
  std::atomic<int> active_transfers_ = 0;
  bool color_streaming_ = false;
  Stream depth_;
  Stream color_;
  std::thread event_thread_;
  // Set as the camera opens.
  bool has_calibration_ = false;
  KinectCalibration calibration_;
  // With EndSignals.
  int end_signals_ = 0;
  // The color chip's exposure, with kinect_color_exposure. Frames being read
  // out and being exposed as it changes are still the old ones.
  static constexpr int kFramesToExposure = 2;
  bool has_color_exposure_ = false;
  // Without it, the console's read mode was written (SetUpColorChip).
  bool has_chip_start_ = false;
  uint16_t chip_found_exposure_[xe::countof(kChipExposure)] = {};
  uint16_t chip_found_settings_[xe::countof(kChipConsoleSettings)] = {};
  // Whether SetUpColorExposure read chip_found_settings_ at this start.
  bool chip_found_read_ = false;
  std::thread exposure_thread_;
  mutable std::mutex exposure_mutex_;
  std::condition_variable exposure_wake_;
  // While leaving, and while it talks to the camera.
  bool exposure_leaving_ = false;
  bool exposure_busy_ = false;
  ColorExposure exposure_own_;
  ColorExposure exposure_now_;
  ColorExposure exposure_wanted_;
  bool exposure_wanted_manual_ = false;
  std::atomic<bool> exposure_manual_ = false;
  std::atomic<bool> exposure_changed_ = false;
  std::atomic<bool> exposure_sending_ = false;
  std::atomic<int> exposure_frames_left_ = 0;
  std::atomic<float> exposure_gain_left_ = 1.0f;
  uint32_t exposure_log_count_ = 0;
  // Full detail views of the color picture, set on the exposure's thread with
  // its lock held: the one asked for, the one the chip was last told to read
  // and since when, until a frame showing it arrives, and the one the frames
  // show. view_frame_ is written with the lock held on the thread handling
  // the color stream's events, which reads it without.
  std::atomic<bool> has_color_views_ = false;
  // Set when CheckColorAtView starts the color stream again, until a frame.
  std::atomic<bool> color_restarted_ = false;
  // When it last had the stream on again, with the exposure's lock held.
  std::chrono::steady_clock::time_point color_restart_time_;
  uint32_t color_restart_count_ = 0;
  ColorView view_wanted_;
  ColorView view_chip_;
  ColorView view_frame_;
  bool view_changed_ = false;
  bool view_pending_ = false;
  bool view_on_chip_ = false;
  bool view_on_chip_known_ = false;
  std::chrono::steady_clock::time_point view_change_time_;
  uint32_t last_color_timestamp_ = 0;
  // From one color frame to the next, while no view is on its way.
  uint32_t color_frame_ticks_ = kChipFrameTicks;
  uint32_t view_log_count_ = 0;
  // A title's metering window, as 0x226 and 0x227 are to hold it and as they
  // read back.
  uint16_t metering_wanted_[2] = {};
  uint16_t metering_now_[2] = {};
  bool metering_changed_ = false;
  uint32_t metering_log_count_ = 0;
};

// The motor device: the tilt motor, its accelerometer and the LED.
//
// Titles ask for the motor's state many times a frame (4D5308C9: its main
// thread twice and its NUI thread twice, through NuiCameraElevationGetAngle
// and XamNuiCameraTiltGetStatus), and each read is a USB control transfer of
// about 5 ms. So a host thread keeps the state fresh and GetState returns the
// latest without waiting on USB. Idea from Kixenia by davicarlos
// (https://github.com/davicarlos/kixenia, commit c14c08987). It reads as often
// as the console's kernel does, and keeps the same means (KinectMotor::State).
class KinectMotorLinux : public KinectMotor {
 public:
  ~KinectMotorLinux() override {
    EndSignals::Remove(end_signals_);
    {
      std::lock_guard<std::mutex> lock(poll_mutex_);
      stop_polling_ = true;
    }
    poll_wake_.notify_all();
    if (poll_thread_.joinable()) {
      poll_thread_.join();
    }
    if (handle_) {
      usb_.libusb_close(handle_);
    }
    if (context_) {
      usb_.libusb_exit(context_);
    }
  }

  bool Initialize() {
    if (!usb_.Load()) {
      return false;
    }
    if (usb_.libusb_init(&context_) < 0) {
      context_ = nullptr;
      return false;
    }
    handle_ = usb_.libusb_open_device_with_vid_pid(context_, kVendorMicrosoft,
                                                   kProductKinectMotor);
    if (!handle_) {
      XELOGW(
          "Kinect: no Kinect for Xbox 360 motor found, or no permission to "
          "open it (USB {:04x}:{:04x}), so it won't tilt",
          kVendorMicrosoft, kProductKinectMotor);
      return false;
    }
    // A first state before any title asks, then the poller.
    PollOnce();
    poll_thread_ = std::thread([this] { PollLoop(); });
    end_signals_ = EndSignals::Add([this] { SetLed(Led::kOff); });
    return true;
  }

  bool SetLed(Led led) override {
    std::lock_guard<std::mutex> lock(mutex_);
    return usb_.libusb_control_transfer(handle_, 0x40, 0x06, uint16_t(led), 0,
                                        nullptr, 0, kControlTimeoutMs) >= 0;
  }

  bool SetTilt(int degrees) override {
    degrees = std::clamp(degrees, -kMaxTiltDegrees, kMaxTiltDegrees);
    std::lock_guard<std::mutex> lock(mutex_);
    // In half degrees, relative to gravity.
    const bool sent = usb_.libusb_control_transfer(
                          handle_, 0x40, 0x31, uint16_t(int16_t(degrees * 2)),
                          0, nullptr, 0, kControlTimeoutMs) >= 0;
    // So the title sees the motor start moving without waiting a full period.
    {
      std::lock_guard<std::mutex> poll_lock(poll_mutex_);
      poll_now_ = true;
    }
    poll_wake_.notify_all();
    return sent;
  }

  bool StopTilt() override {
    bool sent;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      // The console kernel's stop for this motor (0x30), as found by
      // davicarlos for Kixenia (src/xenia/kernel/util/kinect_detroit.h).
      sent = usb_.libusb_control_transfer(handle_, 0x40, 0x30, 0, 0, nullptr, 0,
                                          kControlTimeoutMs) >= 0;
    }
    {
      std::lock_guard<std::mutex> poll_lock(poll_mutex_);
      poll_now_ = true;
    }
    poll_wake_.notify_all();
    return sent;
  }

  bool GetState(State& state) override {
    std::lock_guard<std::mutex> lock(state_mutex_);
    if (!state_valid_) {
      return false;
    }
    state = state_;
    return true;
  }

 private:
  // As often as the console's kernel reads it.
  static constexpr auto kPollPeriod = std::chrono::milliseconds(15);

  // The mean of the last count reads of each axis.
  void Mean(int count, int16_t out[3]) const {
    const int n = std::min(count, reads_);
    for (int i = 0; i < 3; ++i) {
      int32_t sum = 0;
      for (int k = 0; k < n; ++k) {
        sum +=
            history_[(next_read_ + kGravityReads - 1 - k) % kGravityReads][i];
      }
      out[i] = n ? int16_t(sum / n) : 0;
    }
  }

  // Reads the state from the device into the cache.
  void PollOnce() {
    uint8_t reply[10];
    bool read;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      read = usb_.libusb_control_transfer(handle_, 0xC0, 0x32, 0, 0, reply,
                                          sizeof(reply),
                                          kControlTimeoutMs) == sizeof(reply);
    }
    std::lock_guard<std::mutex> lock(state_mutex_);
    state_valid_ = read;
    if (read) {
      for (int i = 0; i < 3; ++i) {
        state_.accel[i] = int16_t(reply[2 + i * 2] << 8 | reply[3 + i * 2]);
        history_[next_read_][i] = state_.accel[i];
      }
      next_read_ = (next_read_ + 1) % kGravityReads;
      reads_ = std::min(reads_ + 1, kGravityReads);
      Mean(kFilteredReads, state_.filtered);
      Mean(kGravityReads, state_.gravity);
      state_.tilt_half_degrees = int8_t(reply[8]);
      state_.status = TiltStatus(reply[9]);
    }
  }

  void PollLoop() {
    std::unique_lock<std::mutex> lock(poll_mutex_);
    while (!stop_polling_) {
      lock.unlock();
      PollOnce();
      lock.lock();
      poll_wake_.wait_for(lock, kPollPeriod,
                          [this] { return stop_polling_ || poll_now_; });
      poll_now_ = false;
    }
  }

  Libusb usb_;
  libusb_context* context_ = nullptr;
  libusb_device_handle* handle_ = nullptr;
  // Held for every USB request to the device.
  std::mutex mutex_;
  // With EndSignals.
  int end_signals_ = 0;
  // The latest state read.
  std::mutex state_mutex_;
  State state_ = {};
  bool state_valid_ = false;
  // The last kGravityReads accelerometer reads, a ring.
  int16_t history_[kGravityReads][3] = {};
  int next_read_ = 0;
  int reads_ = 0;
  // The poller.
  std::thread poll_thread_;
  std::mutex poll_mutex_;
  std::condition_variable poll_wake_;
  bool stop_polling_ = false;
  bool poll_now_ = false;
};

}  // namespace

namespace {
std::unique_ptr<KinectMotor> OpenKinectMotor() {
  auto motor = std::make_unique<KinectMotorLinux>();
  if (!motor->Initialize()) {
    return nullptr;
  }
  return motor;
}

std::unique_ptr<KinectCamera> OpenKinectCamera() {
  auto camera = std::make_unique<KinectCameraLinux>();
  if (!camera->Initialize()) {
    return nullptr;
  }
  return camera;
}
}  // namespace
#else
namespace {
std::unique_ptr<KinectMotor> OpenKinectMotor() { return nullptr; }
std::unique_ptr<KinectCamera> OpenKinectCamera() { return nullptr; }
}  // namespace
#endif

std::unique_ptr<KinectMotor> KinectMotor::CreateSimulated() {
  return std::make_unique<KinectMotorSimulated>();
}

float KinectMotor::SimulatedTiltDegrees() {
  return SimulatedTilt::Get().Degrees();
}

std::unique_ptr<KinectMotor> KinectMotor::Open() {
  if (!cvars::kinect_playback_path.empty()) {
    return CreateSimulated();
  }
  return OpenKinectMotor();
}

std::unique_ptr<KinectCamera> KinectCamera::Open(
    const std::filesystem::path& /*storage_root*/) {
  if (!cvars::kinect_playback_path.empty()) {
    auto playback = std::make_unique<KinectCameraPlayback>();
    if (!playback->Initialize(cvars::kinect_playback_path)) {
      return nullptr;
    }
    return playback;
  }
  return OpenKinectCamera();
}

void LeaveKinectStopped() {
#if XE_PLATFORM_LINUX
  EndSignals::LeaveAllStopped(std::chrono::seconds(2));
#endif
}

}  // namespace nui
}  // namespace kernel
}  // namespace xe
