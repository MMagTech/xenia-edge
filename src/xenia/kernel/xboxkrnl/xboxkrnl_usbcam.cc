/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// Kinect parts started by dcwestra (https://github.com/dcwestra/xenia-edge).

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>

#include "xenia/base/cvar.h"
#include "xenia/base/logging.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/nui/kinect_camera.h"
#include "xenia/kernel/nui/kinect_microphones.h"
#include "xenia/kernel/nui/nui_data_store.h"
#include "xenia/kernel/nui/nui_microphones.h"
#include "xenia/kernel/nui/pscam_device.h"
#include "xenia/kernel/util/shim_utils.h"
#include "xenia/kernel/xboxkrnl/xboxkrnl_private.h"
#include "xenia/xbox.h"

DEFINE_bool(log_kinect, false,
            "Log the Kinect camera requests titles make, with their "
            "parameters, and every 10 seconds what the microphones hear. It "
            "also saves pictures of the room, and of whoever is in it, every "
            "300 frames, as kinect_*.raw in the cache folder.",
            "Kernel");
DECLARE_bool(allow_nui_initialization);
DECLARE_bool(kinect_color_exposure);

namespace xe {
namespace kernel {
namespace xboxkrnl {

dword_result_t XUsbcamCreate_entry(dword_t buffer,
                                   dword_t buffer_size,  // 0x4B000 640x480?
                                   lpdword_t handle_out) {
  // This function should return success.
  // It looks like it only allocates space for usbcam support.
  // returning error code might cause games to initialize incorrectly.
  // "Carcassonne" initalization function checks for result from this
  // function. If value is different than 0 instead of loading
  // rest of the game it returns from initalization function and tries
  // to run game normally which causes crash, due to uninitialized data.
  return X_STATUS_SUCCESS;
}
DECLARE_XBOXKRNL_EXPORT1(XUsbcamCreate, kNone, kStub);

enum class XUsbCamState : uint32_t {
  CamNotConnected = 0x00000000,
  CamInitilizied = 0x00000001,
  CamConnected = 0x00000002,
};

dword_result_t XUsbcamGetState_entry() {
  return static_cast<uint32_t>(XUsbCamState::CamNotConnected);
}
DECLARE_XBOXKRNL_EXPORT1(XUsbcamGetState, kNone, kStub);

// The Kinect camera (PrimeSense) interface. A title's NUI runtime makes every
// request through it, each a structure starting with the request code, +16
// the title's own context, and +20 a completion routine for those completed
// later. See also docs/nui.md of ryantimjohn/xenia-canary, which agrees with
// what Fable: The Journey (4D530A1A) asks.
enum class PsCamRequest : uint32_t {
  // Out +4: the sensor's state, polled every frame. 4 is ready, on which a
  // title starts its streams, and 2 is streaming. Still 4 once a title has
  // started, it takes the sensor as stopped and its NUI runtime goes idle.
  kGetState = 0x00,
  // Stops the streams.
  kStop = 0x02,
  // A frame buffer to fill, completed through the routine it names.
  kQueueFrameBuffer = 0x05,
  // The depth to color matching in the older form, 0x1090 bytes out.
  kGetOldColorMatching = 0x0B,
  // The sensor's version, which picks the older or the newer matching.
  kGetVersion = 0x0D,
  // The depth to color matching in the newer form.
  kGetColorMatching = 0x0E,
  // Sets the camera's timing, completed later.
  kSetTiming = 0x0F,
  // A 8192-entry table of the millimeters each raw depth value stands for,
  // which the skeletal tracker takes as its metric depth. Without it, the
  // title makes an identity table.
  kGetDepthTable = 0x18,
  // Fourteen timing values in microseconds, which the runtime multiplies by
  // 50 into timebase ticks.
  kGetTiming = 0x19,
  // Starts the streams, +28 the color mode: 1 for 8-bit Bayer at 30 frames a
  // second, 3 for YUV at 15.
  kStart = 0x1B,
  // Unpacks a packed depth frame.
  kUnpackDepth = 0x1E,
  // +28 not 0: depth is to be handed over packed.
  kSetPackedDepth = 0x21,
  // Sets the color stream's settings, completed later: from +28, flags, and
  // at +36 1 for a window of the sensor's full resolution rather than all of
  // it, whose center is +40, +44 full-resolution pixels from the sensor's
  // (see PsCamDevice::ColorSettings), then the exposure: at +52 1 for the
  // camera's own and 0 for one set here, red, green and blue gains at +76..+84
  // and the time in milliseconds at +88, 16.16 fixed point, valid where the
  // flags' bits 1-3 and 0 are set. What the title's runtime calls them and
  // keeps them within is readable in it (4D5308C9: 0x829FE378 and
  // 0x829FEBC0); +52 and the milliseconds were found by davicarlos for Kixenia
  // (https://github.com/davicarlos/kixenia, docs/kixenia/kinect/
  // kinect-ajustes-de-camera.md).
  kSetColorSettings = 0x23,
  // Reads back the settings 0x23 set.
  kGetColorSettings = 0x24,
  // +4, +8: a Kinect calibration card scale and offset for the driver to
  // work depth out with from now on, not stored on the sensor (xam 17559
  // sends it at sensor start with the stored pair, 0x817FCA90, and for a
  // caller of export 0x86C, 0x817FCAE8).
  kSetCardCalibration = 0x28,
  // Out +4, +8: the Kinect calibration card's scale and offset the driver
  // works depth out with (xam's XamNuiGetLoadedDepthCalibration, 0x817FCB40).
  kGetCardCalibration = 0x2C,
  // +4 a selector, +8 a buffer, +0xC its size, +0x10 where the size given
  // back goes. Selector 0x100: the lens numbers, four floats (xam's
  // XamNuiGetCameraIntrinsics, 0x816F9B90). Selector 1 (the color exposure
  // tables, XamNuiGetTrueColorInfo) isn't answered here.
  kGetCameraInfo = 0x2E,
};
// What these hold was found by davicarlos for Kixenia (https://github.com/
// davicarlos/kixenia, src/xenia/kernel/xboxkrnl/xboxkrnl_pscam.cc).
struct X_PSCAM_VERSION_REQUEST {
  xe::be<uint32_t> code;
  uint8_t major;                // 0x04
  uint8_t minor;                // 0x05
  xe::be<uint16_t> build;       // 0x06
  xe::be<uint32_t> chip;        // 0x08
  xe::be<uint16_t> fpga;        // 0x0C
  xe::be<uint16_t> unknown_0e;  // 0
  uint8_t unknown_10[2];
  xe::be<uint16_t> unknown_12[2];
};
static_assert_size(X_PSCAM_VERSION_REQUEST, 0x18);
struct X_PSCAM_MATCHING_REQUEST {
  xe::be<uint32_t> code;
  xe::be<uint32_t> unknown_04;
  // Two curves' factors, as the sensor has them.
  xe::be<uint32_t> curves[nui::KinectCalibration::kColorMatchingWords];  // 0x08
  uint8_t unknown_7c[0x100C];
  // With these, a title works out how much further over nearer things are: the
  // cameras' distance over the size of a pixel, taking the width of the frame
  // that size is of over 640 as how many of them a pixel of its own is. 1280,
  // by what is seen on a Kinect for Xbox 360 (model 1414): half as far over as
  // with 640.
  xe::be<double> reference_distance;    // 0x1088
  xe::be<double> reference_pixel_size;  // 0x1090
  xe::be<uint16_t> frame_width;         // 0x1098
  xe::be<uint16_t> unknown_109a;        // 10
  xe::be<uint32_t> unknown_109c;
  xe::be<double> offset;          // 0x10A0, pixels, as libfreenect has it
  xe::be<double> color_distance;  // 0x10A8
};
static_assert_size(X_PSCAM_MATCHING_REQUEST, 0x10B0);
// From this version on a title asks kGetColorMatching.
constexpr uint8_t kPsCamMatchingMajor = 5;
constexpr uint8_t kPsCamMatchingMinor = 1;
constexpr uint32_t kPsCamStateStreaming = 2;
constexpr uint32_t kPsCamStateReady = 4;
// Of the timing values, only the frame period (+36) is ever tested: zero
// skips the end of the camera's configuration and the runtime's per-frame
// graphics and exposure work.
constexpr uint32_t kPsCamTimingFramePeriodIndex = 8;
constexpr uint32_t kPsCamFramePeriodUs = 33333;
constexpr uint32_t kColorExposureAutomatic = 1;
constexpr uint32_t kPsCamDepthTableSize = 8192;
// Whether the last depth table came from the sensor's calibration, for the
// request log.
static bool depth_table_calibrated = false;
// 0x2E's selector for the lens numbers, and their size.
constexpr uint32_t kPsCamInfoLensNumbers = 0x100;
constexpr uint32_t kPsCamLensNumbersSize = 16;

// The settings a kSetColorSettings request holds.
nui::PsCamDevice::ColorSettings ReadColorSettings(
    const xe::be<uint32_t>* request) {
  nui::PsCamDevice::ColorSettings settings;
  settings.window = request[9] == 1;
  settings.window_x = int32_t(uint32_t(request[10]));
  settings.window_y = int32_t(uint32_t(request[11]));
  const uint32_t flags = request[7];
  // Bits 0 to 3 mark what a title sets: the time, then the gains. What it
  // leaves out is the camera's to choose.
  settings.manual_exposure =
      request[13] != kColorExposureAutomatic && (flags & 0xF);
  if (flags & 1) {
    settings.exposure_ms = float(request[22]) / 65536.0f;
  }
  for (uint32_t i = 0; i < 3; ++i) {
    if (flags & (2u << i)) {
      settings.gains[i] = float(request[19 + i]) / 65536.0f;
    }
  }
  if (!cvars::kinect_color_exposure) {
    // The gains multiply the camera's own pictures, which its white balance
    // has already balanced. A gain left out is the camera's to keep, so it
    // follows the green one, or the one set, rather than staying at 1: a
    // title that sets only one, as Kinect Sports (4D5308C9) does for the
    // second while it films the players (0x822A23E0 through 0x829FEBC0,
    // flags 0x40000005), would otherwise tint the picture with it.
    float set = 0.0f;
    for (int i : {1, 0, 2}) {
      if (settings.gains[i] > 0.0f) {
        set = settings.gains[i];
        break;
      }
    }
    for (float& gain : settings.gains) {
      if (!(gain > 0.0f)) {
        gain = set > 0.0f ? set : 1.0f;
      }
    }
  }
  // The metering window, +60 to +72, 16.16 fractions of the picture: left,
  // top, width, height. One outside the picture is left as it was.
  float metering[4];
  for (uint32_t i = 0; i < 4; ++i) {
    metering[i] = float(int32_t(uint32_t(request[15 + i]))) / 65536.0f;
  }
  if (metering[0] >= 0.0f && metering[1] >= 0.0f && metering[2] > 0.0f &&
      metering[3] > 0.0f && metering[0] + metering[2] <= 1.001f &&
      metering[1] + metering[3] <= 1.001f) {
    std::copy_n(metering, 4, settings.metering);
  }
  return settings;
}

// With kinect_color_exposure, what titles ask the color camera for and are
// told it uses: the first of each, then every hundredth.
void LogColorExposure(const char* what, uint32_t& count, bool manual,
                      float exposure_ms, const float gains[3]) {
  if (!cvars::kinect_color_exposure || (count >= 40 && count % 100)) {
    ++count;
    return;
  }
  ++count;
  XELOGI("Kinect: color {} #{}{}: {:.1f} ms, gains {:.2f} {:.2f} {:.2f}", what,
         count, manual ? "" : " (the camera's own exposure)", exposure_ms,
         gains[0], gains[1], gains[2]);
}

// The always-on record of what titles ask of the sensor and what they were
// answered: an info line the first time each request is made, whether or not
// any switch is on, so nothing a title asks for goes unanswered in silence.
// Each line ends with one word for what the answer was: honoured (the sensor
// does it), software (done to the picture or a number afterwards), fixed (a
// constant) or dropped (success, nothing done). Request numbers and settings
// only: no frame contents and nothing that identifies a sensor or a player.
//
// To keep it cheap, each request shows its first 3, then only one whose
// settings or answer changed, at most one a second; and once a minute a line
// counts all of them, as a summary does when the sensor stops.
enum class Answer { kHonoured, kSoftware, kFixed, kDropped, kCount };
const char* const kAnswerWords[] = {"honoured", "software", "fixed", "dropped"};

class PsCamRequestLog {
 public:
  static PsCamRequestLog& Get() {
    static PsCamRequestLog log;
    return log;
  }

  // Whether the request with these settings and answer (key) gets a line.
  // A request made for several streams in turn is kept apart by stream. One
  // of a kind (a nonzero kind) not seen before always gets one, so a change
  // that comes in a burst, and is then left in place, is never hidden.
  bool Wants(uint32_t code, uint32_t stream, uint64_t key, uint64_t kind) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto now = std::chrono::steady_clock::now();
    if (minute_start_ == std::chrono::steady_clock::time_point()) {
      minute_start_ = now;
    } else if (now - minute_start_ >= std::chrono::minutes(1)) {
      LogCounts("in the last minute", minute_);
      minute_.clear();
      minute_start_ = now;
    }
    Code& c = codes_[uint64_t(stream) << 32 | code];
    const bool new_kind = kind && c.kinds.insert(kind).second;
    if (c.shown < kShownInFull || new_kind ||
        (key != c.key && now - c.last_shown >= std::chrono::seconds(1))) {
      ++c.shown;
      c.key = key;
      c.last_shown = now;
      return true;
    }
    return false;
  }

  void Count(uint32_t code, Answer answer) {
    std::lock_guard<std::mutex> lock(mutex_);
    ++minute_[code][size_t(answer)];
    ++run_[code][size_t(answer)];
  }

  // For a 0x23 from another block of the title's color settings (the top two
  // bits of its flags) than the one before: the number of that change, from
  // 1. Else 0.
  uint32_t ColorBlockChange(uint32_t block) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (block == color_block_) {
      return 0;
    }
    color_block_ = block;
    return ++color_block_changes_;
  }

  void Summary() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!run_.empty()) {
      LogCounts("this run", run_);
    }
    run_.clear();
    minute_.clear();
  }

 private:
  static constexpr uint32_t kShownInFull = 3;
  struct Code {
    uint32_t shown = 0;
    uint64_t key = 0;
    std::chrono::steady_clock::time_point last_shown;
    std::set<uint64_t> kinds;
  };
  using Counts =
      std::map<uint32_t, std::array<uint64_t, size_t(Answer::kCount)>>;

  static void LogCounts(const char* when, const Counts& counts) {
    if (counts.empty()) {
      return;
    }
    std::string text;
    uint64_t totals[size_t(Answer::kCount)] = {};
    for (const auto& [code, answers] : counts) {
      text += fmt::format("{}0x{:02X}", text.empty() ? "" : ", ", code);
      for (size_t i = 0; i < answers.size(); ++i) {
        if (answers[i]) {
          text += fmt::format(" {} {}", answers[i], kAnswerWords[i]);
          totals[i] += answers[i];
        }
      }
    }
    XELOGI(
        "Kinect: requests {}: {}. In all {} honoured, {} software, {} fixed, "
        "{} dropped",
        when, text, totals[0], totals[1], totals[2], totals[3]);
  }

  std::mutex mutex_;
  std::map<uint64_t, Code> codes_;
  Counts minute_;
  Counts run_;
  std::chrono::steady_clock::time_point minute_start_;
  // No block is all ones.
  uint32_t color_block_ = 0xFFFFFFFF;
  uint32_t color_block_changes_ = 0;
};

// FNV-1a, over the words that make a request or its answer what it is.
uint64_t KeyOf(std::initializer_list<uint64_t> words) {
  uint64_t key = 0xCBF29CE484222325ull;
  for (uint64_t word : words) {
    key = (key ^ word) * 0x100000001B3ull;
  }
  return key;
}

float Fixed16(uint32_t value) { return float(int32_t(value)) / 65536.0f; }

// A gain or a time in tenths of a doubling, so that the small steps a chip's
// own exposure makes, or a title's loop, don't each count as a change.
int64_t Tenths(float value) {
  return value > 0.0f ? std::lround(std::log2(value) * 10.0f) : -1000;
}

// What a request asked, as it was before it was answered: up to 0x80 bytes,
// no further than the end of its page.
struct AskedWords {
  uint32_t words[32] = {};
  explicit AskedWords(lpvoid_t request_ptr) {
    const uint32_t address = request_ptr.guest_address();
    const uint32_t bytes =
        std::min<uint32_t>(sizeof(words), 0x1000 - (address & 0xFFF)) & ~3u;
    const auto* source = request_ptr.as<const xe::be<uint32_t>*>();
    for (uint32_t i = 0; i < bytes / 4; ++i) {
      words[i] = source[i];
    }
  }
  uint32_t operator[](size_t i) const { return words[i]; }
};

// The text of a line is only made when it's shown.
template <typename Asked, typename Answered>
void LogRequest(uint32_t code, Answer answer, uint64_t key, Asked asked,
                Answered answered, uint32_t stream = 0, uint64_t kind = 0) {
  PsCamRequestLog& log = PsCamRequestLog::Get();
  log.Count(code, answer);
  if (log.Wants(code, stream, key, kind)) {
    XELOGI("Kinect: title asks 0x{:02X} {}. Answered: {} ({})", code,
           std::string(asked()), std::string(answered()),
           kAnswerWords[size_t(answer)]);
  }
}

// What a request asked and what the handler above answered, read from the
// request as it was before (asked) and after (request).
void LogPsCamRequest(const AskedWords& asked, const xe::be<uint32_t>* request,
                     X_STATUS result, nui::PsCamDevice* device) {
  const uint32_t code = asked[0];
  auto status = [result]() {
    return result == X_STATUS_SUCCESS ? std::string("success")
           : result == X_STATUS_PENDING
               ? std::string("pending")
               : fmt::format("{:08X}", uint32_t(result));
  };
  switch (PsCamRequest(code)) {
    case PsCamRequest::kGetState: {
      const uint32_t state = request[1];
      LogRequest(
          code, Answer::kHonoured, state, [&] { return "the sensor's state"; },
          [&] {
            return fmt::format("{} ({})", state,
                               state == 0   ? "no sensor"
                               : state == 2 ? "streaming"
                               : state == 4 ? "ready"
                                            : "?");
          });
      return;
    }
    case PsCamRequest::kStop:
      LogRequest(
          code, Answer::kDropped, 0, [&] { return "stop"; },
          [&] {
            return "success; the streams keep running and the buffers waiting "
                   "are kept";
          });
      return;
    case PsCamRequest::kQueueFrameBuffer: {
      const uint32_t stream = asked[6];
      const uint32_t size = asked[8];
      LogRequest(
          code, Answer::kHonoured, KeyOf({stream, size, result}),
          [&] {
            return fmt::format("a frame buffer for {}, {:X} bytes",
                               stream == 4   ? "depth"
                               : stream == 2 ? "color"
                                             : fmt::format("stream {}", stream),
                               size);
          },
          [&] { return status(); }, stream);
      return;
    }
    case PsCamRequest::kGetOldColorMatching:
      LogRequest(
          code, Answer::kDropped, 0,
          [&] { return "the depth to color matching (older form)"; },
          [&] {
            return "success, nothing written; color is shifted by a fixed "
                   "amount instead";
          });
      return;
    case PsCamRequest::kGetVersion:
    case PsCamRequest::kGetColorMatching: {
      nui::KinectCalibration calibration;
      const bool known = device->GetColorMatching(calibration);
      const bool version = PsCamRequest(code) == PsCamRequest::kGetVersion;
      LogRequest(
          code, known ? Answer::kHonoured : Answer::kDropped, known,
          [&] {
            return version ? "the sensor's version"
                           : "the depth to color matching (newer form)";
          },
          [&] {
            return !known    ? std::string(
                                "success, nothing written; color is shifted by "
                                "a fixed amount instead")
                   : version ? fmt::format("{}.{}.{}, the sensor's own",
                                           calibration.version_major,
                                           calibration.version_minor,
                                           calibration.version_build)
                             : std::string(
                                   "the sensor's own; color is handed over as "
                                   "the sensor sends it");
          });
      return;
    }
    case PsCamRequest::kSetTiming: {
      const bool zero = !(asked[7] | asked[8] | asked[9] | asked[10]);
      LogRequest(
          code, Answer::kDropped, zero,
          [&] {
            return fmt::format("frame timing for stream {:X}{}", asked[6],
                               zero ? ", all zero" : "");
          },
          [&] { return "completed, nothing sent to the sensor"; }, asked[6]);
      return;
    }
    case PsCamRequest::kGetDepthTable:
      LogRequest(
          code, Answer::kSoftware, KeyOf({asked[1], asked[3], result}),
          [&] {
            return fmt::format("the depth table, mode {}, {} entries", asked[1],
                               asked[3]);
          },
          [&] {
            return fmt::format(
                "{}, {} entries from {}, mode ignored, "
                "0 up to 800 mm and from 4000 mm",
                status(), asked[3],
                depth_table_calibrated ? "the sensor's calibration"
                                       : "a general formula");
          });
      return;
    case PsCamRequest::kSetCardCalibration: {
      float scale, offset;
      std::memcpy(&scale, &asked.words[1], sizeof(scale));
      std::memcpy(&offset, &asked.words[2], sizeof(offset));
      LogRequest(
          code, Answer::kSoftware, KeyOf({asked[1], asked[2], result}),
          [&] {
            return fmt::format("the calibration card pair {:.4f} and {:.1f} mm",
                               scale, offset);
          },
          [&] {
            return status() +
                   ", in force for the depth table, nothing written to the "
                   "sensor";
          });
      return;
    }
    case PsCamRequest::kGetCardCalibration: {
      const auto* pair = reinterpret_cast<const xe::be<float>*>(request + 1);
      LogRequest(
          code, Answer::kFixed, KeyOf({uint32_t(request[1]), result}),
          [&] { return std::string("the calibration card's pair in force"); },
          [&] {
            return fmt::format("{}, {:.4f} and {:.1f} mm", status(),
                               float(pair[0]), float(pair[1]));
          });
      return;
    }
    case PsCamRequest::kGetCameraInfo:
      LogRequest(
          code,
          asked[1] == kPsCamInfoLensNumbers ? Answer::kFixed : Answer::kDropped,
          KeyOf({asked[1], asked[3], result}),
          [&] {
            return fmt::format("the camera's numbers, selector {:X}, {} bytes",
                               asked[1], asked[3]);
          },
          [&] {
            return asked[1] == kPsCamInfoLensNumbers
                       ? status() + ", the color camera's nominal lens numbers"
                       : std::string("success, nothing done");
          });
      return;
    case PsCamRequest::kGetTiming:
      LogRequest(
          code, Answer::kFixed, 0, [&] { return "the timing figures"; },
          [&] {
            return fmt::format(
                "frame period {} us, the other 13 zero (the "
                "timing isn't steered)",
                uint32_t(request[1 + kPsCamTimingFramePeriodIndex]));
          });
      return;
    case PsCamRequest::kStart: {
      const uint32_t mode = asked[7];
      LogRequest(
          code, mode == 1 ? Answer::kHonoured : Answer::kDropped, mode,
          [&] { return fmt::format("start, color mode {}", mode); },
          [&] {
            return mode == 1 ? std::string(
                                   "success; streams from the first buffer, "
                                   "color 8-bit Bayer at 30 a second")
                             : fmt::format(
                                   "success; color stays mode 1 "
                                   "(mode {} isn't supported)",
                                   mode);
          });
      return;
    }
    case PsCamRequest::kUnpackDepth:
      LogRequest(
          code, Answer::kDropped, 0, [&] { return "to unpack a depth frame"; },
          [&] {
            return "success, nothing done (frames are handed over unpacked)";
          });
      return;
    case PsCamRequest::kSetPackedDepth: {
      const bool packed = asked[7] != 0;
      LogRequest(
          code, packed ? Answer::kDropped : Answer::kHonoured, packed,
          [&] {
            return packed ? "depth handed over packed"
                          : "depth handed over unpacked";
          },
          [&] {
            return packed ? "success; depth stays unpacked to 16 bits"
                          : "success";
          });
      return;
    }
    case PsCamRequest::kSetColorSettings: {
      // Words as in ReadColorSettings: +28 flags, +32 the color mode, +36 to
      // +44 the window, +48 the exposure compensation, +52 the exposure
      // mode, +56 the auto exposure's frames, +60 to +72 the metering window,
      // +76 to +84 the gains, +88 the time, +92 to +100 three more.
      const uint32_t flags = asked[7];
      // A title's Kinect runtime keeps two blocks of color settings, and the
      // flags' top two bits say which one a request sends: 0x80000000 the one
      // its identity runtime takes pictures of a face with, the window on the
      // head, and 0x40000000 the one for all other times (read in the
      // console's Kinect ID setup, 17559). It sends the first from the start
      // of such a job and the second once none is left, so a line each time
      // the bits change shows when a job began and ended: the first two
      // hundred changes, then every fiftieth. With the window's words, +36 to
      // +44, as the request has them.
      const uint32_t block = flags & 0xC0000000;
      if (const uint32_t change =
              PsCamRequestLog::Get().ColorBlockChange(block);
          change && (change <= 200 || !(change % 50))) {
        XELOGI(
            "Kinect: title sends its {} color settings now (change {}): flags "
            "{:08X}, window {} at {}, {}",
            block == 0x80000000   ? "face"
            : block == 0x40000000 ? "normal"
                                  : "other",
            change, flags, asked[9], int32_t(asked[10]), int32_t(asked[11]));
      }
      const bool automatic = asked[13] == kColorExposureAutomatic;
      const bool manual = !automatic && (flags & 0xF);
      const float time = Fixed16(asked[22]);
      const float gains[3] = {Fixed16(asked[19]), Fixed16(asked[20]),
                              Fixed16(asked[21])};
      const bool on_chip = device->HasChipExposure();
      auto asked_text = [&]() {
        return fmt::format(
            "color settings: flags {:08X}, color mode {}, window {}, "
            "compensation {:.2f}, exposure mode {} ({}), auto frames {}, "
            "metering {:.2f} {:.2f} {:.2f} {:.2f}, time {:.1f} ms, gains "
            "{:.2f} "
            "{:.2f} {:.2f}, then {:X} {:X} {:X}",
            flags, asked[8], asked[9] == 1 ? "on" : "off", Fixed16(asked[12]),
            asked[13],
            automatic        ? "camera's own"
            : asked[13] == 0 ? "manual"
            : asked[13] == 2 ? "title's own"
                             : "?",
            asked[14], Fixed16(asked[15]), Fixed16(asked[16]),
            Fixed16(asked[17]), Fixed16(asked[18]), time, gains[0], gains[1],
            gains[2], asked[23], asked[24], asked[25]);
      };
      std::string answered;
      Answer answer;
      if (on_chip) {
        answered = manual ? "time and gains set on the sensor"
                          : "the sensor's own exposure";
        answer = Answer::kHonoured;
      } else {
        answered = manual ? "the sensor keeps its own exposure, time dropped, "
                            "gains multiply the picture"
                          : "the sensor's own exposure";
        answer = manual ? Answer::kDropped : Answer::kHonoured;
      }
      // What the console's driver would also set, and isn't here.
      auto is_near = [](uint32_t value, float fraction) {
        return std::abs(Fixed16(value) - fraction) < 0.005f;
      };
      const bool metering_default =
          is_near(asked[15], 0.1f) && is_near(asked[16], 0.1f) &&
          is_near(asked[17], 0.8f) && is_near(asked[18], 0.8f);
      if (on_chip) {
        answered += ", metering window set on the sensor";
      } else if (!metering_default) {
        answered += ", metering window dropped";
        answer = Answer::kDropped;
      }
      if (asked[12]) {
        answered += ", compensation dropped";
        answer = Answer::kDropped;
      }
      answered +=
          asked[9] == 1 ? ", window enlarged from the 640x480 picture" : "";
      LogRequest(
          code, answer,
          KeyOf({flags, asked[8], asked[9] == 1, asked[12], asked[13],
                 asked[14], asked[15], asked[16], asked[17], asked[18],
                 uint64_t(Tenths(time)), uint64_t(Tenths(gains[0])),
                 uint64_t(Tenths(gains[1])), uint64_t(Tenths(gains[2])),
                 asked[23], asked[24], asked[25], on_chip}),
          asked_text, [&] { return answered; }, 0,
          // Each combination of what the title marks as set (the low
          // four bits of the flags, their top two bits, and the
          // exposure mode) is shown the first time it comes.
          uint64_t(flags & 0xC000000F) << 8 | (asked[13] & 0xFF) |
              uint64_t(1) << 40);
      return;
    }
    case PsCamRequest::kGetColorSettings: {
      const float time = Fixed16(request[22]);
      const float gains[3] = {Fixed16(request[19]), Fixed16(request[20]),
                              Fixed16(request[21])};
      const bool on_chip = device->HasChipExposure();
      LogRequest(
          code, Answer::kFixed,
          KeyOf({uint64_t(Tenths(time)), uint64_t(Tenths(gains[0])),
                 uint64_t(Tenths(gains[1])), uint64_t(Tenths(gains[2])),
                 request[15], request[16], request[17], request[18], on_chip}),
          [&] { return "to read the color settings back"; },
          [&] {
            return fmt::format(
                "{} {:.1f} ms, gains {:.2f} {:.2f} {:.2f}, metering {:.2f} "
                "{:.2f} {:.2f} {:.2f}; fixed flags {:08X}, color mode {}, "
                "mains {}",
                on_chip ? "the sensor's" : "fixed", time, gains[0], gains[1],
                gains[2], Fixed16(request[15]), Fixed16(request[16]),
                Fixed16(request[17]), Fixed16(request[18]),
                uint32_t(request[7]), uint32_t(request[8]),
                uint32_t(request[23]));
          });
      return;
    }
    default:
      LogRequest(
          code, Answer::kDropped, 0,
          [&] {
            std::string bytes;
            for (uint32_t i = 0; i < 32; ++i) {
              bytes += fmt::format("{}{:08X}", i ? " " : "", asked[i]);
            }
            return "an unknown request: " + bytes;
          },
          [] { return "success, nothing done"; });
      return;
  }
}

X_STATUS AnswerPsCamRequest(lpvoid_t request_ptr, nui::PsCamDevice* device);

dword_result_t PsCamDeviceRequest_entry(lpvoid_t request_ptr,
                                        const ppc_context_t& ctx) {
  if (!request_ptr) {
    return X_STATUS_INVALID_PARAMETER;
  }
  auto request = request_ptr.as<xe::be<uint32_t>*>();
  const uint32_t code = request[0];
  if (cvars::log_kinect && code != uint32_t(PsCamRequest::kGetState)) {
    std::string bytes;
    const uint8_t* data = request_ptr.as<const uint8_t*>();
    for (uint32_t i = 0; i < 64; ++i) {
      bytes += fmt::format("{}{:02X}", i && !(i & 3) ? " " : "", data[i]);
    }
    XELOGI("log_kinect: PsCamDeviceRequest {:02X} at {:08X} from {:08X}: {}",
           code, request_ptr.guest_address(), uint32_t(ctx->lr), bytes);
  }
  if (!cvars::allow_nui_initialization) {
    return X_E_FAIL;
  }
  nui::PsCamDevice* device = kernel_state()->pscam_device();
  const AskedWords asked(request_ptr);
  const X_STATUS result = AnswerPsCamRequest(request_ptr, device);
  LogPsCamRequest(asked, request, result, device);
  return result;
}
DECLARE_XBOXKRNL_EXPORT1(PsCamDeviceRequest, kNone, kStub);

// The device door of a sensor whose tilt controller is type 1, the first
// Kinect for Xbox 360 (model 1414). Of its requests, at +8, only the serial
// number's is answered (found by davicarlos for Kixenia,
// https://github.com/davicarlos/kixenia): 0x770D4, with at +0x1C the buffer's
// size and at +0x20 the buffer, which gets the number's characters, 16 bits
// each, little-endian. Read so by xam 17559's XamNuiGetDeviceSerialNumber
// (0x817F99A0) and the dashboard's Kinect calibration card, which reads it
// itself. As there, every sensor answers twelve zeros: never the real
// sensor's, which would let a title tell one person's sensor from another's.
// Done at once, so the completion at +0x10 and +0x14 isn't called.
dword_result_t DetroitDeviceRequest_entry(lpvoid_t request_ptr) {
  constexpr uint32_t kGetSerialNumber = 0x770D4;
  constexpr char kSerialNumber[] = "000000000000";
  if (!request_ptr) {
    return X_STATUS_INVALID_PARAMETER;
  }
  if (!kernel_state()->kinect_motor()) {
    return X_STATUS_DEVICE_NOT_CONNECTED;
  }
  auto* request = request_ptr.as<xe::be<uint32_t>*>();
  const uint32_t code = request[2];
  if (code != kGetSerialNumber) {
    static std::set<uint32_t> logged;
    if (logged.insert(code).second) {
      XELOGI("Kinect: title asks the 1414's door {:X}. Answered: not supported",
             code);
    }
    return X_STATUS_NOT_SUPPORTED;
  }
  const uint32_t size = request_ptr.as<const xe::be<uint16_t>*>()[0xE];
  const uint32_t buffer_ptr = request[8];
  if (!buffer_ptr) {
    return X_STATUS_INVALID_PARAMETER;
  }
  uint8_t* buffer =
      kernel_state()->memory()->TranslateVirtual<uint8_t*>(buffer_ptr);
  std::memset(buffer, 0, size);
  for (uint32_t i = 0; i + 1 < sizeof(kSerialNumber) && 2 * i + 1 < size;
       ++i) {
    buffer[2 * i] = uint8_t(kSerialNumber[i]);
  }
  return X_STATUS_SUCCESS;
}
DECLARE_XBOXKRNL_EXPORT1(DetroitDeviceRequest, kNone, kSketchy);

// The device door of the Kinect's microphone array, which on the later model
// (1473, tilt controller type 2) also gives the serial number (request 0x2B,
// read so by xam 17559's XamNuiGetDeviceSerialNumber and the dashboard's
// Kinect Tuner). The request number is at +0, an event at +0xC and a
// completion at +0x10. The kernel's side isn't read: what is answered here is
// what the Tuner's sound part (Dash.NuiTroubleshooter.lex, 17559) and xam
// 17559's copy of the same request code take from it. Done at once, so the
// completion isn't called. Other requests aren't answered: titles read the
// microphones through XamVoiceGetMicArrayAudio.
namespace {
// The array's state, one word back at +4. The sound part's microphone
// calibration goes on only with 2 (0x9CB6B83C, else 0x8AC80002: "Make sure
// the sensor is plugged in"); what the other values mean isn't read. xam's
// firmware update waits for 4 instead (0x819852A0), which isn't done here.
constexpr uint32_t kMcaGetState = 0x00;
constexpr uint32_t kMcaStateReady = 2;
// The name of the firmware running, 0x50 bytes at +0x14. Both callers go on
// only if it's "Audios" (0x9CBB3CD8, xam 0x81983900), the audio firmware
// (audios.bin) this emulator uploads before the microphones stream.
constexpr uint32_t kMcaGetFirmwareName = 0x0C;
constexpr uint32_t kMcaFirmwareNameSize = 0x50;
// A message for the firmware's audio processing: its address at +0x14 and
// size at +0x18 (0x9CBB3FD0, xam 0x81983E98). The sound part sends the
// microphone calibration it measured, 0x64014 bytes with message number 0
// (after davicarlos's kixenia, usb_audio.h), and the console keeps it in
// MicArrayCalibrate.data. The sound part first writes "DMEC" at its start
// (0x9CB6B780), kixenia's copy of the file starts "CEMD", so either is
// taken. Here it's kept on this computer, in the NUI data store, as it came,
// and sent to the sensor's working memory when its microphones next open
// (NuiMicrophones::OpenSource).
constexpr uint32_t kMcaSendAudioMessage = 0x0E;

X_STATUS KeepAudioMessage(uint32_t message_ptr, uint32_t size) {
  if (!message_ptr || size < 12) {
    return X_STATUS_INVALID_PARAMETER;
  }
  const uint8_t* message =
      kernel_state()->memory()->TranslateVirtual<const uint8_t*>(message_ptr);
  const bool calibration_magic = std::memcmp(message, "DMEC", 4) == 0 ||
                                 std::memcmp(message, "CEMD", 4) == 0;
  const bool number_zero = std::memcmp(message + 8, "\0\0\0\0", 4) == 0;
  if (!calibration_magic || !number_zero ||
      size != nui::KinectMicrophones::kCalibrationSize) {
    XELOGI("Kinect: microphone array message of {} bytes starting "
           "{:02X} {:02X} {:02X} {:02X}, number {:02X}, not sent",
           size, message[0], message[1], message[2], message[3],
           message[8] | message[11]);
    return X_STATUS_SUCCESS;
  }
  if (!kernel_state()->nui_data_store()->Write(
          nui::NuiDataStore::Kind::kSystem,
          nui::NuiMicrophones::kCalibrationKey,
          nui::NuiMicrophones::kCalibrationVersion, message, size)) {
    XELOGE("Kinect: the microphone calibration couldn't be kept");
    return X_STATUS_UNSUCCESSFUL;
  }
  XELOGI("Kinect: microphone calibration kept on this computer ({} bytes)",
         size);
  return X_STATUS_SUCCESS;
}
}  // namespace

dword_result_t McaDeviceRequest_entry(lpvoid_t request_ptr) {
  if (!request_ptr) {
    return X_STATUS_INVALID_PARAMETER;
  }
  if (!kernel_state()->kinect_motor() ||
      !kernel_state()->nui_microphones()->available()) {
    return X_STATUS_DEVICE_NOT_CONNECTED;
  }
  auto* request = request_ptr.as<xe::be<uint32_t>*>();
  const uint32_t code = request[0];
  static std::set<uint32_t> logged;
  const bool first = logged.insert(code).second;
  switch (code) {
    case kMcaGetState:
      if (first) {
        XELOGI("Kinect: title asks the microphone array's state. Answered: {}",
               kMcaStateReady);
      }
      request[1] = kMcaStateReady;
      return X_STATUS_SUCCESS;
    case kMcaGetFirmwareName: {
      if (first) {
        XELOGI("Kinect: title asks the microphone array's firmware. "
               "Answered: Audios");
      }
      char* name = request_ptr.as<char*>() + 0x14;
      std::memset(name, 0, kMcaFirmwareNameSize);
      std::memcpy(name, "Audios", 6);
      return X_STATUS_SUCCESS;
    }
    case kMcaSendAudioMessage:
      return KeepAudioMessage(request[5], request[6]);
    default:
      break;
  }
  if (first) {
    XELOGI("Kinect: title asks the microphone array's door {:X}. Answered: "
           "not supported",
           code);
  }
  return X_STATUS_NOT_SUPPORTED;
}
DECLARE_XBOXKRNL_EXPORT1(McaDeviceRequest, kNone, kSketchy);

X_STATUS AnswerPsCamRequest(lpvoid_t request_ptr, nui::PsCamDevice* device) {
  auto request = request_ptr.as<xe::be<uint32_t>*>();
  switch (PsCamRequest(uint32_t(request[0]))) {
    case PsCamRequest::kGetState:
      request[1] = !device->IsAvailable()  ? 0
                   : device->IsStreaming() ? kPsCamStateStreaming
                                           : kPsCamStateReady;
      return X_STATUS_SUCCESS;
    case PsCamRequest::kQueueFrameBuffer:
      return device->QueueFrameBuffer(request_ptr.guest_address());
    case PsCamRequest::kGetVersion: {
      nui::KinectCalibration calibration;
      if (!device->GetColorMatching(calibration)) {
        // Reads as 0.0, for which a title asks the older matching.
        return X_STATUS_SUCCESS;
      }
      auto* version = request_ptr.as<X_PSCAM_VERSION_REQUEST*>();
      std::memset(&version->major, 0,
                  sizeof(*version) - offsetof(X_PSCAM_VERSION_REQUEST, major));
      version->major = std::max(calibration.version_major, kPsCamMatchingMajor);
      version->minor = std::max(calibration.version_minor, kPsCamMatchingMinor);
      version->build = calibration.version_build;
      version->chip = calibration.chip;
      version->fpga = calibration.fpga;
      return X_STATUS_SUCCESS;
    }
    case PsCamRequest::kGetColorMatching: {
      nui::KinectCalibration calibration;
      if (!device->GetColorMatching(calibration)) {
        return X_STATUS_SUCCESS;
      }
      auto matching = request_ptr.as<X_PSCAM_MATCHING_REQUEST*>();
      std::memset(
          matching->curves, 0,
          sizeof(*matching) - offsetof(X_PSCAM_MATCHING_REQUEST, curves));
      for (uint32_t i = 0; i < xe::countof(matching->curves); ++i) {
        matching->curves[i] = calibration.color_matching[i];
      }
      matching->reference_distance = double(calibration.reference_distance);
      matching->reference_pixel_size =
          double(calibration.reference_pixel_size);
      matching->frame_width = 1280;
      matching->unknown_109a = 10;
      matching->offset = 0.375;
      matching->color_distance = double(calibration.color_distance);
      return X_STATUS_SUCCESS;
    }
    case PsCamRequest::kGetDepthTable: {
      // +8 the table, +0xC its entry count, of which those past the raw values
      // there are stay 0.
      const uint32_t table_ptr = request[2];
      const uint32_t count = request[3];
      if (!table_ptr || count != kPsCamDepthTableSize) {
        return X_STATUS_INVALID_PARAMETER;
      }
      uint16_t distances[nui::kKinectDepthTableSize];
      depth_table_calibrated = device->GetDepthTable(distances);
      auto table =
          kernel_state()->memory()->TranslateVirtual<xe::be<uint16_t>*>(
              table_ptr);
      for (uint32_t raw = 0; raw < count; ++raw) {
        table[raw] = raw < nui::kKinectDepthTableSize ? distances[raw] : 0;
      }
      return X_STATUS_SUCCESS;
    }
    case PsCamRequest::kSetCardCalibration: {
      const auto* pair = reinterpret_cast<const xe::be<float>*>(request + 1);
      if (!device->ApplyCardCalibration(pair[0], pair[1])) {
        return X_STATUS_DEVICE_NOT_CONNECTED;
      }
      return X_STATUS_SUCCESS;
    }
    case PsCamRequest::kGetCardCalibration: {
      float pair[2];
      if (!device->GetCardCalibration(pair)) {
        return X_STATUS_DEVICE_NOT_CONNECTED;
      }
      auto* out = reinterpret_cast<xe::be<float>*>(request + 1);
      out[0] = pair[0];
      out[1] = pair[1];
      return X_STATUS_SUCCESS;
    }
    case PsCamRequest::kGetCameraInfo: {
      if (request[1] != kPsCamInfoLensNumbers) {
        return X_STATUS_SUCCESS;
      }
      const uint32_t buffer_ptr = request[2];
      if (!buffer_ptr || request[3] < kPsCamLensNumbersSize) {
        return X_STATUS_INVALID_PARAMETER;
      }
      float numbers[4];
      if (!device->GetLensNumbers(numbers)) {
        return X_STATUS_DEVICE_NOT_CONNECTED;
      }
      auto* out = kernel_state()->memory()->TranslateVirtual<xe::be<float>*>(
          buffer_ptr);
      for (uint32_t i = 0; i < 4; ++i) {
        out[i] = numbers[i];
      }
      if (const uint32_t size_ptr = request[4]) {
        *kernel_state()->memory()->TranslateVirtual<xe::be<uint32_t>*>(
            size_ptr) = kPsCamLensNumbersSize;
      }
      return X_STATUS_SUCCESS;
    }
    case PsCamRequest::kGetTiming:
      // +4: the values.
      for (uint32_t i = 0; i < 14; ++i) {
        request[1 + i] =
            i == kPsCamTimingFramePeriodIndex ? kPsCamFramePeriodUs : 0;
      }
      return X_STATUS_SUCCESS;
    case PsCamRequest::kGetColorSettings:
      // The settings as 0x23 sends them, at +28: flags, whose low four bits
      // mark the four exposure values at +76 valid (or the runtime asks
      // again), the resolution, the window (off), then the exposure's 16.16
      // fixed point limits and values. A value of 0 would read back as no
      // exposure at all.
      request[7] = 0x8000000F;
      request[8] = 2;
      for (uint32_t i = 9; i < 15; ++i) {
        request[i] = 0;
      }
      {
        // The metering window the camera's own exposure uses, else the
        // kit's default, 0.1 0.1 0.8 0.8.
        float metering[4];
        if (device->GetColorMetering(metering)) {
          for (uint32_t i = 0; i < 4; ++i) {
            request[15 + i] = uint32_t(std::lround(metering[i] * 65536.0f));
          }
        } else {
          request[15] = 0x1999;
          request[16] = 0x1999;
          request[17] = 0xCCCC;
          request[18] = 0xCCCC;
        }
      }
      {
        float exposure_ms, gains[3];
        device->GetColorExposure(exposure_ms, gains);
        for (uint32_t i = 0; i < 3; ++i) {
          request[19 + i] = uint32_t(gains[i] * 65536.0f);
        }
        request[22] = uint32_t(exposure_ms * 65536.0f);
        static uint32_t answers = 0;
        LogColorExposure("read back", answers, true, exposure_ms, gains);
      }
      request[23] = 0;
      return X_STATUS_SUCCESS;
    case PsCamRequest::kSetColorSettings: {
      const nui::PsCamDevice::ColorSettings settings =
          ReadColorSettings(request);
      static uint32_t asks = 0;
      LogColorExposure("asked for", asks, settings.manual_exposure,
                       settings.exposure_ms, settings.gains);
      device->SetColorSettings(settings);
      return device->QueueAsyncCompletion(request_ptr.guest_address());
    }
    case PsCamRequest::kSetTiming:
      // Nothing to set: the camera times and exposes itself. The runtime
      // waits for the completion routine, though, which clears its "a change
      // is in flight" flags.
      return device->QueueAsyncCompletion(request_ptr.guest_address());
    default:
      // Not understood yet - accepted, to see what the title asks next.
      return X_STATUS_SUCCESS;
  }
}

}  // namespace xboxkrnl

namespace nui {
void LogKinectRequestSummary() { xboxkrnl::PsCamRequestLog::Get().Summary(); }
}  // namespace nui

}  // namespace kernel
}  // namespace xe

DECLARE_XBOXKRNL_EMPTY_REGISTER_EXPORTS(Usbcam);
