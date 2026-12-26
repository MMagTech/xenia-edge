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
// Follows libfreenect (https://github.com/OpenKinect/libfreenect) and
// davicarlos's Kixenia (https://github.com/davicarlos/kixenia).

#include "xenia/kernel/nui/kinect_microphones.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <cstring>
#include <thread>
#include <vector>

#include "xenia/apu/audio_system.h"
#include "xenia/base/cvar.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/base/math.h"
#include "xenia/base/string.h"
#include "xenia/kernel/nui/kinect_libusb.h"
#include "xenia/vfs/device.h"
#include "xenia/vfs/devices/xcontent_container_device.h"
#include "xenia/vfs/entry.h"
#include "xenia/vfs/file.h"
#include "xenia/xbox.h"

DEFINE_string(kinect_microphone, "auto",
              "What Kinect titles hear through the Kinect's microphone array: "
              "\"auto\" or \"kinect\" for the Kinect's own microphones; "
              "\"off\" for none.",
              "Kernel");
DEFINE_path(kinect_audio_firmware_path, "",
            "The Kinect's audio firmware, which its microphones need: "
            "audios.bin, or the system package FFFE07DF00000001 it's in, from "
            "the $SystemUpdate folder of an Xbox 360 system update. Without "
            "it, the one of the installed system files (Tools > Install System "
            "Files) is used, or that package installed with File > Install "
            "Content.",
            "Kernel");
DEFINE_int32(kinect_microphone_gain, 8,
             "Multiply the average of the Kinect's four microphones by this. "
             "Titles get it in place of the mix the Kinect makes itself, and "
             "it comes out quieter than some expect (kixenia found Nike+ "
             "Kinect Training hears \"Xbox\" at 1 but the command after it "
             "only at 8). The four microphones themselves go to titles as the "
             "Kinect sends them.",
             "Kernel");
DEFINE_bool(kinect_sensor_echo_cancellation, false,
            "Give the Kinect the sound being played, and titles its own mix of "
            "the microphones with that sound taken out, in place of their "
            "average. For this, the copy of the audio firmware loaded into the "
            "sensor's working memory is changed to be read more often; nothing "
            "permanent is written to the sensor, which forgets it when it "
            "loses power. A sensor already awake has to lose power first. "
            "Linux only, audio firmware 2.1.810 only.",
            "Kernel");
DEFINE_path(kinect_microphone_playback_path, "",
            "Play a recording of a Kinect's four microphones to titles, over "
            "and over, instead of opening the Kinect's: a WAV file of 4 "
            "channels, 32-bit, 16 kHz, as the sensor sends them.",
            "Kernel");

namespace xe {
namespace kernel {
namespace nui {

void MicrophoneWindowQueue::Push(const MicrophoneWindow& window) {
  std::lock_guard<std::mutex> lock(mutex_);
  windows_[written_ % kCapacity] = window;
  ++written_;
  // Behind by more than a burst of arrivals would put it, as a recording
  // clock a little faster than the title's would leave it: catch up.
  if (written_ - read_ > kMaxBacklog) {
    read_ = written_ - kPrime;
  }
}

bool MicrophoneWindowQueue::Pop(MicrophoneWindow& window) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!primed_) {
    if (written_ - read_ < kPrime) {
      return false;
    }
    primed_ = true;
  }
  if (read_ == written_) {
    primed_ = false;
    return false;
  }
  window = windows_[read_ % kCapacity];
  ++read_;
  return true;
}

namespace {

constexpr uint32_t kFirmwareMagic = 0xCA77F00D;

uint32_t LoadLe32(const uint8_t* p) {
  return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 |
         uint32_t(p[3]) << 24;
}

// Fills the processed mix with the four microphones' average, louder by
// kinect_microphone_gain. The four stay as the sensor sends them, which is what
// the console's own sound test measures: it takes a room for quiet while peaks
// stay under -45 dBFS (Dash.NuiTroubleshooter.lex 17559, 0x9CB5DFC0, 60 on its
// scale of 20 * log10(peak) + 105). A quiet room in a normal house measured -50
// to -63 as sent, and was too noisy for it 8 times louder.
void AverageMicrophones(MicrophoneWindow& window) {
  const int64_t gain = cvars::kinect_microphone_gain;
  for (uint32_t i = 0; i < MicrophoneWindow::kSamples; ++i) {
    int64_t sum = 0;
    for (uint32_t m = 0; m < MicrophoneWindow::kMicrophones; ++m) {
      sum += window.microphones[m][i];
    }
    window.processed[i] = int16_t(
        std::clamp<int64_t>(sum * gain / MicrophoneWindow::kMicrophones / 65536,
                            INT16_MIN, INT16_MAX));
  }
}

bool IsAudioFirmware(const std::vector<uint8_t>& data) {
  return data.size() >= 28 && LoadLe32(data.data()) == kFirmwareMagic;
}

bool ReadHostFile(const std::filesystem::path& path,
                  std::vector<uint8_t>& data) {
  FILE* file = xe::filesystem::OpenFile(path, "rb");
  if (!file) {
    return false;
  }
  data.clear();
  uint8_t buffer[0x10000];
  size_t read;
  while ((read = fread(buffer, 1, sizeof(buffer), file)) > 0) {
    data.insert(data.end(), buffer, buffer + read);
  }
  fclose(file);
  return true;
}

// audios.bin from the system package FFFE07DF00000001.
bool ReadFirmwareFromPackage(const std::filesystem::path& path,
                             std::vector<uint8_t>& data) {
  auto device = vfs::XContentContainerDevice::CreateContentDevice("", path);
  if (!device || !device->Initialize()) {
    return false;
  }
  // Public on the base class.
  vfs::Entry* entry =
      static_cast<vfs::Device*>(device.get())->ResolvePath("audios.bin");
  vfs::File* file = nullptr;
  if (!entry || XFAILED(entry->Open(vfs::FileAccess::kFileReadData, &file))) {
    return false;
  }
  data.resize(entry->size());
  size_t bytes_read = 0;
  const X_STATUS status = file->ReadSync(data, 0, &bytes_read);
  file->Destroy();
  return XSUCCEEDED(status) && bytes_read == data.size();
}

}  // namespace

std::vector<uint8_t> FindAudioFirmware(
    const std::filesystem::path& content_root,
    const std::filesystem::path& system_files_path) {
  std::vector<uint8_t> data;
  if (!cvars::kinect_audio_firmware_path.empty()) {
    const std::filesystem::path& path = cvars::kinect_audio_firmware_path;
    if ((ReadHostFile(path, data) && IsAudioFirmware(data)) ||
        (ReadFirmwareFromPackage(path, data) && IsAudioFirmware(data))) {
      return data;
    }
    XELOGW(
        "Kinect: {} is neither the Kinect's audio firmware nor a package "
        "with it",
        xe::strip_pii(xe::path_to_utf8(path)));
    return {};
  }
  // Where Tools > Install System Files puts the package.
  if (ReadFirmwareFromPackage(system_files_path / "sysext" / "Content" /
                                  "0000000000000000" / "FFFE07DF" / "00008000" /
                                  "FFFE07DF00000001",
                              data) &&
      IsAudioFirmware(data)) {
    return data;
  }
  // Where File > Install Content puts the package's files.
  const std::filesystem::path installed =
      content_root / "0000000000000000" / "FFFE07DF" / "00008000";
  std::error_code ec;
  for (const auto& entry : std::filesystem::directory_iterator(installed, ec)) {
    if (entry.is_directory(ec) &&
        ReadHostFile(entry.path() / "audios.bin", data) &&
        IsAudioFirmware(data)) {
      return data;
    }
  }
  return {};
}

namespace {

#if XE_PLATFORM_LINUX

constexpr uint16_t kVendorMicrosoft = 0x045E;
constexpr uint16_t kProductKinectAudio = 0x02AD;
// The audio device's boot loader, which is all it runs after power-up, takes
// commands on 0x01 (a header, then the data in 512-byte packets) and answers
// each on 0x81. The firmware written in pages and started, the device leaves
// the bus and comes back with its audio interfaces. From libfreenect and
// kixenia's notes.
constexpr unsigned char kCommandEndpoint = 0x01;
constexpr unsigned char kReplyEndpoint = 0x81;
constexpr uint32_t kCommandMagic = 0x06022009;
constexpr uint32_t kReplyMagic = 0x0A6FE000;
constexpr uint32_t kCommandWrite = 0x03;
constexpr uint32_t kCommandExecute = 0x04;
constexpr uint32_t kFirmwarePageBytes = 0x4000;
// The running firmware takes a message for its audio processing in three
// commands: its size, its data in blocks, and its end. All it does with one is
// in the sensor's working memory, lost with the firmware when the sensor loses
// power (read in audios.bin 2.1.810: 0x81F20, 0x82000, 0x81FE0, and 0x84F30
// for the calibration; none of them leads to its flash driver at 0xA2EA0).
// Layout from libfreenect (loader.c) and kixenia (usb_audio_libusb.cc).
constexpr uint32_t kCommandMessageStart = 0x133;
constexpr uint32_t kCommandMessageBlock = 0x134;
constexpr uint32_t kCommandMessageEnd = 0x135;
constexpr uint32_t kMessageBlockBytes = 0x4000;
constexpr uint32_t kBulkPacketBytes = 512;
constexpr unsigned int kBulkTimeoutMs = 1000;
constexpr auto kReenumerateTimeout = std::chrono::seconds(10);
constexpr auto kReenumeratePollInterval = std::chrono::milliseconds(250);
// The firmware streams each 16 ms window as 524-byte isochronous packets on
// 0x82: a 12-byte header (magic, channel, window number), then 512 bytes.
// Channel 1 is the processed mix (256 16-bit samples), and channels 2 to 9
// the halves of the four microphones (128 32-bit samples each), all
// little-endian. It expects a stream to its speaker endpoint 0x02 alongside,
// the reference for its echo cancellation.
constexpr unsigned char kMicrophoneEndpoint = 0x82;
constexpr unsigned char kSpeakerEndpoint = 0x02;
constexpr int kMicrophonePacketBytes = 524;
constexpr int kMicrophoneHeaderBytes = 12;
constexpr uint32_t kMicrophonePacketMagic = 0x80000080;
constexpr int kSpeakerPacketBytes = 76;
constexpr int kSpeakerHeaderBytes = 4;
constexpr int kTransferCount = 8;
constexpr int kPacketsPerTransfer = 16;
// How often the microphone endpoint asks to be read (bInterval 5): once every
// 16 microframes, 2 ms. The raw microphones fill that, so the processed mix
// stops once the firmware is out of buffers.
constexpr int kMicrophoneIntervalMicroframes = 16;
// The instruction in audios.bin 2.1.810 that writes that bInterval in the
// device's description of itself (0x82324, strb r7,[r1,#0x26], where r7 is 5),
// and the same with r2, which holds 3 since 0x82298: once every 0.5 ms.
constexpr uint32_t kIntervalFirmwareBase = 0x80000;
constexpr uint32_t kIntervalFirmwareSize = 0x73E00;
constexpr uint32_t kIntervalValueOffset = 0x2298;
constexpr uint32_t kIntervalValueWord = 0xE3A02003;
constexpr uint32_t kIntervalOffset = 0x2324;
constexpr uint32_t kIntervalWord = 0xE5C17026;
constexpr uint32_t kIntervalFasterWord = 0xE5C12026;
// Channels 2 to 9 as bits 1 to 8.
constexpr uint32_t kRawChannels = 0x1FE;
constexpr uint32_t kProcessedChannel = 0x1;

class KinectMicrophonesLinux : public KinectMicrophones {
 public:
  ~KinectMicrophonesLinux() override {
    Stop();
    if (handle_) {
      for (int interface_number : claimed_) {
        usb_.libusb_release_interface(handle_, interface_number);
      }
      usb_.libusb_close(handle_);
    }
    if (context_) {
      usb_.libusb_exit(context_);
    }
  }

  bool Initialize(const std::filesystem::path& content_root,
                  const std::filesystem::path& system_files_path,
                  const std::vector<uint8_t>& calibration) {
    if (!usb_.Load() || usb_.libusb_init(&context_) < 0) {
      context_ = nullptr;
      return false;
    }
    handle_ = usb_.libusb_open_device_with_vid_pid(context_, kVendorMicrosoft,
                                                   kProductKinectAudio);
    if (!handle_) {
      XELOGW(
          "Kinect: no Kinect for Xbox 360 audio device found, or no "
          "permission to open it (USB {:04x}:{:04x})",
          kVendorMicrosoft, kProductKinectAudio);
      return false;
    }
    if (InterfaceCount() < 2) {
      // Still the boot loader: the firmware is lost whenever the sensor loses
      // power.
      std::vector<uint8_t> firmware =
          FindAudioFirmware(content_root, system_files_path);
      if (firmware.empty()) {
        XELOGW(
            "Kinect: the microphones need the Kinect's audio firmware, which "
            "comes with the system files (Tools > Install System Files)");
        return false;
      }
      if (cvars::kinect_sensor_echo_cancellation) {
        ReadFaster(firmware);
      }
      if (!UploadFirmware(firmware) || !Reopen()) {
        return false;
      }
    }
    microphone_interval_ = MicrophoneInterval();
    use_processed_ = cvars::kinect_sensor_echo_cancellation &&
                     microphone_interval_ < kMicrophoneIntervalMicroframes;
    if (use_processed_) {
      XELOGI("Kinect: the sensor cancels the sound being played");
    } else if (cvars::kinect_sensor_echo_cancellation) {
      XELOGW(
          "Kinect: the sensor can't cancel the sound being played: its audio "
          "firmware is another version, or was already running, until the "
          "sensor loses power");
    }
    for (int interface_number = 0; interface_number < 2; ++interface_number) {
      if (usb_.libusb_kernel_driver_active(handle_, interface_number) == 1) {
        usb_.libusb_detach_kernel_driver(handle_, interface_number);
      }
      const int result = usb_.libusb_claim_interface(handle_, interface_number);
      if (result < 0) {
        XELOGW("Kinect: can't claim audio interface {} ({})", interface_number,
               usb_.libusb_error_name(result));
        return false;
      }
      claimed_.push_back(interface_number);
    }
    // The microphones work without it, so a failure isn't one of theirs: the
    // console goes on as well (xam 17559, 0x817F9550).
    if (!calibration.empty()) {
      if (SendCalibration(calibration)) {
        XELOGI(
            "Kinect: microphone calibration sent to the sensor's working "
            "memory ({} bytes)",
            calibration.size());
      } else {
        XELOGW("Kinect: the sensor didn't take the microphone calibration");
      }
    }
    return Start();
  }

  std::string name() const override { return "Kinect microphone array"; }

  bool ReadWindow(MicrophoneWindow& window) override {
    return queue_.Pop(window);
  }

  bool takes_played_sound() const override { return use_processed_; }

  void AddPlayedFrame(const int16_t* samples) override {
    std::lock_guard<std::mutex> lock(played_mutex_);
    std::copy_n(samples, kPlayedFrameSamples,
                played_[played_written_ % kPlayedCapacity]);
    ++played_written_;
    if (played_written_ - played_read_ > kPlayedMaxBacklog) {
      played_read_ = played_written_ - kPlayedPrime;
    }
  }

 private:
  static constexpr uint64_t kPlayedCapacity = 16;
  static constexpr uint64_t kPlayedPrime = 2;
  static constexpr uint64_t kPlayedMaxBacklog = 6;
  static_assert(kPlayedMaxBacklog < kPlayedCapacity);

  int InterfaceCount() {
    libusb_config_descriptor* config = nullptr;
    if (usb_.libusb_get_active_config_descriptor(
            usb_.libusb_get_device(handle_), &config) < 0) {
      return 0;
    }
    const int count = config->bNumInterfaces;
    usb_.libusb_free_config_descriptor(config);
    return count;
  }

  // In microframes, from the microphone endpoint's description.
  int MicrophoneInterval() {
    int interval = kMicrophoneIntervalMicroframes;
    libusb_config_descriptor* config = nullptr;
    if (usb_.libusb_get_active_config_descriptor(
            usb_.libusb_get_device(handle_), &config) < 0) {
      return interval;
    }
    if (config->bNumInterfaces && config->interface[0].num_altsetting) {
      const libusb_interface_descriptor& setting =
          config->interface[0].altsetting[0];
      for (int i = 0; i < setting.bNumEndpoints; ++i) {
        const libusb_endpoint_descriptor& endpoint = setting.endpoint[i];
        if (endpoint.bEndpointAddress == kMicrophoneEndpoint) {
          interval = 1 << (std::clamp<int>(endpoint.bInterval, 1, 16) - 1);
        }
      }
    }
    usb_.libusb_free_config_descriptor(config);
    return interval;
  }

  // Has the microphone endpoint ask to be read every 0.5 ms, in this copy of
  // the firmware only, which goes to the sensor's working memory. Left as it
  // is if it isn't the version this was read in.
  static void ReadFaster(std::vector<uint8_t>& firmware) {
    if (firmware.size() < kIntervalFirmwareSize ||
        LoadLe32(firmware.data() + 12) != kIntervalFirmwareBase ||
        LoadLe32(firmware.data() + 16) != kIntervalFirmwareSize ||
        LoadLe32(firmware.data() + kIntervalValueOffset) !=
            kIntervalValueWord ||
        LoadLe32(firmware.data() + kIntervalOffset) != kIntervalWord) {
      return;
    }
    for (int b = 0; b < 4; ++b) {
      firmware[kIntervalOffset + b] = uint8_t(kIntervalFasterWord >> (b * 8));
    }
  }

  bool Bulk(unsigned char endpoint, uint8_t* data, int bytes,
            int* transferred_out = nullptr) {
    int transferred = 0;
    const int result = usb_.libusb_bulk_transfer(handle_, endpoint, data, bytes,
                                                 &transferred, kBulkTimeoutMs);
    if (transferred_out) {
      *transferred_out = transferred;
      return result >= 0;
    }
    if (result < 0 || transferred != bytes) {
      XELOGW("Kinect: audio boot loader transfer failed ({}, {} of {} bytes)",
             usb_.libusb_error_name(result), transferred, bytes);
      return false;
    }
    return true;
  }

  // A boot loader command and its reply, all little-endian.
  bool BootCommand(uint32_t command, uint32_t address, const uint8_t* data,
                   uint32_t bytes) {
    uint8_t header[24] = {};
    const uint32_t words[] = {kCommandMagic, tag_, bytes, command, address, 0};
    for (size_t i = 0; i < xe::countof(words); ++i) {
      for (int b = 0; b < 4; ++b) {
        header[i * 4 + b] = uint8_t(words[i] >> (b * 8));
      }
    }
    if (!Bulk(kCommandEndpoint, header, sizeof(header))) {
      return false;
    }
    for (uint32_t sent = 0; sent < bytes; sent += kBulkPacketBytes) {
      if (!Bulk(kCommandEndpoint, const_cast<uint8_t*>(data + sent),
                int(std::min(kBulkPacketBytes, bytes - sent)))) {
        return false;
      }
    }
    uint8_t reply[kBulkPacketBytes];
    int transferred = 0;
    if (!Bulk(kReplyEndpoint, reply, sizeof(reply), &transferred) ||
        transferred != 12 || LoadLe32(reply) != kReplyMagic ||
        LoadLe32(reply + 4) != tag_) {
      XELOGW("Kinect: no reply from the audio boot loader to command {}",
             command);
      return false;
    }
    ++tag_;
    return true;
  }

  // The firmware's header: magic, version, the address it's loaded at, its
  // size and its entry point. It's written from its start, header included.
  bool UploadFirmware(const std::vector<uint8_t>& firmware) {
    const uint32_t base = LoadLe32(firmware.data() + 12);
    const uint32_t size = LoadLe32(firmware.data() + 16);
    const uint32_t entry = LoadLe32(firmware.data() + 20);
    if (size > firmware.size()) {
      XELOGW("Kinect: the audio firmware is cut short");
      return false;
    }
    XELOGI("Kinect: uploading the audio firmware ({} bytes)", size);
    if (usb_.libusb_claim_interface(handle_, 0) < 0) {
      XELOGW("Kinect: can't claim the audio boot loader");
      return false;
    }
    bool ok = true;
    for (uint32_t offset = 0; ok && offset < size;
         offset += kFirmwarePageBytes) {
      ok = BootCommand(kCommandWrite, base + offset, firmware.data() + offset,
                       std::min(kFirmwarePageBytes, size - offset));
    }
    ok = ok && BootCommand(kCommandExecute, entry, nullptr, 0);
    usb_.libusb_release_interface(handle_, 0);
    return ok;
  }

  // A command to the running firmware, its data, and its reply. The header is
  // a word shorter than the boot loader's.
  bool FirmwareCommand(uint32_t command, uint32_t argument, const uint8_t* data,
                       uint32_t bytes) {
    uint8_t header[20];
    const uint32_t words[] = {kCommandMagic, tag_, bytes, command, argument};
    for (size_t i = 0; i < xe::countof(words); ++i) {
      for (int b = 0; b < 4; ++b) {
        header[i * 4 + b] = uint8_t(words[i] >> (b * 8));
      }
    }
    if (!Bulk(kCommandEndpoint, header, sizeof(header))) {
      return false;
    }
    for (uint32_t sent = 0; sent < bytes; sent += kBulkPacketBytes) {
      if (!Bulk(kCommandEndpoint, const_cast<uint8_t*>(data + sent),
                int(std::min(kBulkPacketBytes, bytes - sent)))) {
        return false;
      }
    }
    uint8_t reply[kBulkPacketBytes];
    int transferred = 0;
    if (!Bulk(kReplyEndpoint, reply, sizeof(reply), &transferred) ||
        transferred != 12 || LoadLe32(reply) != kReplyMagic ||
        LoadLe32(reply + 4) != tag_ || LoadLe32(reply + 8) != 0) {
      XELOGW("Kinect: the audio firmware refused command {:X}", command);
      return false;
    }
    ++tag_;
    return true;
  }

  // Sent whole or not at all: the first command that fails ends it, and the
  // firmware only acts on a message once it has its end.
  bool SendCalibration(const std::vector<uint8_t>& message) {
    static constexpr uint8_t kStart[12] = {'C', 'E', 'M', 'D'};
    if (message.size() != kCalibrationSize ||
        std::memcmp(message.data(), kStart, sizeof(kStart)) != 0) {
      XELOGW("Kinect: the kept microphone calibration isn't one, not sent");
      return false;
    }
    if (!FirmwareCommand(kCommandMessageStart, kCalibrationSize, nullptr, 0)) {
      return false;
    }
    for (uint32_t offset = 0; offset < kCalibrationSize;
         offset += kMessageBlockBytes) {
      if (!FirmwareCommand(
              kCommandMessageBlock, offset, message.data() + offset,
              std::min(kMessageBlockBytes, kCalibrationSize - offset))) {
        return false;
      }
    }
    return FirmwareCommand(kCommandMessageEnd, kCalibrationSize, nullptr, 0);
  }

  // Waits for the device to come back running the firmware.
  bool Reopen() {
    usb_.libusb_close(handle_);
    handle_ = nullptr;
    const auto deadline =
        std::chrono::steady_clock::now() + kReenumerateTimeout;
    while (std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(kReenumeratePollInterval);
      handle_ = usb_.libusb_open_device_with_vid_pid(context_, kVendorMicrosoft,
                                                     kProductKinectAudio);
      if (handle_ && InterfaceCount() >= 2) {
        XELOGI("Kinect: the audio firmware is running");
        return true;
      }
      if (handle_) {
        usb_.libusb_close(handle_);
        handle_ = nullptr;
      }
    }
    XELOGW("Kinect: the audio device didn't come back after its firmware");
    return false;
  }

  bool Start() {
    running_ = true;
    // All submitted before the event thread, which owns the speaker packets'
    // numbering from then on.
    bool ok = true;
    // As much time in a transfer however often the endpoint is read.
    const int microphone_packets =
        std::max(kPacketsPerTransfer * kMicrophoneIntervalMicroframes /
                     microphone_interval_,
                 1);
    for (int i = 0; ok && i < kTransferCount; ++i) {
      ok = Submit(kMicrophoneEndpoint, kMicrophonePacketBytes,
                  microphone_packets) &&
           Submit(kSpeakerEndpoint, kSpeakerPacketBytes, kPacketsPerTransfer);
    }
    event_thread_ = std::thread([this]() {
      timeval timeout = {0, 50000};
      while (running_ || in_flight_) {
        usb_.libusb_handle_events_timeout_completed(context_, &timeout,
                                                    nullptr);
      }
    });
    if (!ok) {
      XELOGW("Kinect: can't start the microphone stream");
      return false;
    }
    XELOGI("Kinect: microphones streaming");
    return true;
  }

  void Stop() {
    if (!running_.exchange(false)) {
      return;
    }
    // The completions see running_ off and don't resubmit.
    for (libusb_transfer* transfer : transfers_) {
      usb_.libusb_cancel_transfer(transfer);
    }
    if (event_thread_.joinable()) {
      event_thread_.join();
    }
    for (libusb_transfer* transfer : transfers_) {
      usb_.libusb_free_transfer(transfer);
    }
    transfers_.clear();
  }

  bool Submit(unsigned char endpoint, int packet_bytes, int packets) {
    libusb_transfer* transfer = usb_.libusb_alloc_transfer(packets);
    if (!transfer) {
      return false;
    }
    buffers_.emplace_back(size_t(packet_bytes) * packets);
    libusb_fill_iso_transfer(transfer, handle_, endpoint,
                             buffers_.back().data(), packet_bytes * packets,
                             packets, OnTransfer, this, 0);
    libusb_set_iso_packet_lengths(transfer, unsigned(packet_bytes));
    if (endpoint == kSpeakerEndpoint) {
      FillSpeakerPackets(transfer);
    }
    transfers_.push_back(transfer);
    if (usb_.libusb_submit_transfer(transfer) < 0) {
      return false;
    }
    ++in_flight_;
    return true;
  }

  static void LIBUSB_CALL OnTransfer(libusb_transfer* transfer) {
    auto* self = static_cast<KinectMicrophonesLinux*>(transfer->user_data);
    const bool input = transfer->endpoint == kMicrophoneEndpoint;
    if (input && transfer->status == LIBUSB_TRANSFER_COMPLETED) {
      const uint8_t* packet = transfer->buffer;
      for (int i = 0; i < transfer->num_iso_packets; ++i) {
        const libusb_iso_packet_descriptor& descriptor =
            transfer->iso_packet_desc[i];
        if (descriptor.status == LIBUSB_TRANSFER_COMPLETED &&
            descriptor.actual_length == unsigned(kMicrophonePacketBytes)) {
          self->AddPacket(packet);
        }
        packet += descriptor.length;
      }
    }
    if (!input) {
      self->FillSpeakerPackets(transfer);
    }
    if (!self->running_ || transfer->status == LIBUSB_TRANSFER_NO_DEVICE ||
        self->usb_.libusb_submit_transfer(transfer) < 0) {
      if (transfer->status == LIBUSB_TRANSFER_NO_DEVICE) {
        XELOGW("Kinect: the audio device went away");
      }
      --self->in_flight_;
    }
  }

  // The next of the sound being played, whose frames run on from one packet to
  // the next: 128 packets hold three. Silence if none has come.
  void ReadPlayed(uint8_t* out, size_t bytes) {
    while (bytes) {
      if (played_offset_ == sizeof(played_current_)) {
        played_offset_ = 0;
        std::lock_guard<std::mutex> lock(played_mutex_);
        const uint64_t ready = played_written_ - played_read_;
        played_primed_ = ready >= (played_primed_ ? 1 : kPlayedPrime);
        if (played_primed_) {
          std::memcpy(played_current_, played_[played_read_ % kPlayedCapacity],
                      sizeof(played_current_));
          ++played_read_;
        } else {
          std::memset(played_current_, 0, sizeof(played_current_));
        }
      }
      const size_t part =
          std::min(bytes, sizeof(played_current_) - played_offset_);
      std::memcpy(
          out,
          reinterpret_cast<const uint8_t*>(played_current_) + played_offset_,
          part);
      out += part;
      bytes -= part;
      played_offset_ += part;
    }
  }

  // Silence, or the sound being played if the sensor cancels it, with the
  // window and sequence numbers libfreenect found the firmware needs.
  void FillSpeakerPackets(libusb_transfer* transfer) {
    uint8_t* packet = transfer->buffer;
    for (int i = 0; i < transfer->num_iso_packets; ++i) {
      std::memset(packet, 0, kSpeakerPacketBytes);
      packet[0] = uint8_t(speaker_window_);
      packet[1] = uint8_t(speaker_window_ >> 8);
      packet[2] = speaker_sequence_;
      uint8_t marker = 0x01;
      if (speaker_counter_ < 4) {
        marker = uint8_t(
            ((speaker_time_ >> (speaker_counter_ * 4)) & 0xF) << 4 | 0x05);
      } else if (speaker_parity_ == 0 && speaker_counter_ < 8) {
        marker = uint8_t(
            (((speaker_time_ + 23) >> ((speaker_counter_ - 4) * 4)) & 0xF)
                << 4 |
            0x05);
      }
      packet[3] = marker;
      if (use_processed_) {
        ReadPlayed(packet + kSpeakerHeaderBytes,
                   kSpeakerPacketBytes - kSpeakerHeaderBytes);
      }
      ++speaker_sequence_;
      ++speaker_counter_;
      speaker_time_ += speaker_parity_ == 1 ? 6 : 5;
      if (speaker_sequence_ == 0x80 || speaker_sequence_ == 0x2B ||
          speaker_sequence_ == 0x56) {
        if (speaker_sequence_ == 0x80) {
          speaker_sequence_ = 0;
        }
        speaker_counter_ = 0;
        ++speaker_window_;
        if (++speaker_parity_ == 3) {
          speaker_parity_ = 0;
        }
      }
      packet += transfer->iso_packet_desc[i].length;
    }
  }

  void AddPacket(const uint8_t* packet) {
    const uint32_t magic = LoadLe32(packet);
    const uint16_t channel = uint16_t(packet[4] | packet[5] << 8);
    const uint16_t window = uint16_t(packet[8] | packet[9] << 8);
    if (magic != kMicrophonePacketMagic || channel < 1 || channel > 9) {
      return;
    }
    if (window != assembling_window_) {
      FinishWindow();
      assembling_window_ = window;
      assembling_channels_ = 0;
    }
    const uint8_t* samples = packet + kMicrophoneHeaderBytes;
    if (channel == 1) {
      // Left out unless it keeps coming, see FinishWindow. As it is: the
      // firmware sets its level itself (0x8AAA0, from 0x8A460), so it needs no
      // kinect_microphone_gain.
      if (use_processed_) {
        for (uint32_t i = 0; i < MicrophoneWindow::kSamples; ++i) {
          assembling_.processed[i] =
              int16_t(samples[i * 2] | samples[i * 2 + 1] << 8);
        }
        assembling_channels_ |= kProcessedChannel;
      }
      return;
    }
    const uint32_t half_samples = MicrophoneWindow::kSamples / 2;
    int32_t* out = assembling_.microphones[(channel - 2) / 2] +
                   (channel - 2) % 2 * half_samples;
    for (uint32_t i = 0; i < half_samples; ++i) {
      out[i] = int32_t(LoadLe32(samples + i * 4));
    }
    assembling_channels_ |= 1u << (channel - 1);
  }

  void FinishWindow() {
    if ((assembling_channels_ & kRawChannels) != kRawChannels) {
      return;
    }
    if (assembling_channels_ & kProcessedChannel) {
      queue_.Push(assembling_);
      return;
    }
    // The firmware stops sending its processed mix a few windows after
    // starting, with the array calibration a console makes in its Kinect audio
    // tuning as without it, so the microphones' average stands in for all of
    // it. It runs out of packets: the endpoint asks to be read every 2 ms, 8
    // packets a window, which the raw microphones alone fill
    // (kinect_sensor_echo_cancellation).
    AverageMicrophones(assembling_);
    queue_.Push(assembling_);
  }

  Libusb usb_;
  libusb_context* context_ = nullptr;
  libusb_device_handle* handle_ = nullptr;
  std::vector<int> claimed_;
  uint32_t tag_ = 1;

  std::atomic<bool> running_ = false;
  std::atomic<int> in_flight_ = 0;
  std::thread event_thread_;
  std::vector<libusb_transfer*> transfers_;
  std::vector<std::vector<uint8_t>> buffers_;

  // On the event thread only.
  uint16_t speaker_window_ = 0;
  uint8_t speaker_sequence_ = 0;
  uint32_t speaker_counter_ = 0;
  uint32_t speaker_parity_ = 0;
  uint32_t speaker_time_ = 0;
  MicrophoneWindow assembling_ = {};
  uint16_t assembling_window_ = 0;
  uint32_t assembling_channels_ = 0;
  int16_t played_current_[kPlayedFrameSamples] = {};
  size_t played_offset_ = sizeof(played_current_);
  bool played_primed_ = false;

  // Set before the event thread starts.
  int microphone_interval_ = kMicrophoneIntervalMicroframes;
  bool use_processed_ = false;

  std::mutex played_mutex_;
  int16_t played_[kPlayedCapacity][kPlayedFrameSamples] = {};
  uint64_t played_written_ = 0;
  uint64_t played_read_ = 0;

  MicrophoneWindowQueue queue_;
};

std::unique_ptr<KinectMicrophones> OpenKinectMicrophones(
    const std::filesystem::path& content_root,
    const std::filesystem::path& system_files_path,
    const std::vector<uint8_t>& calibration) {
  auto microphones = std::make_unique<KinectMicrophonesLinux>();
  if (!microphones->Initialize(content_root, system_files_path, calibration)) {
    return nullptr;
  }
  return microphones;
}

#else

std::unique_ptr<KinectMicrophones> OpenKinectMicrophones(
    const std::filesystem::path& content_root,
    const std::filesystem::path& system_files_path,
    const std::vector<uint8_t>& calibration) {
  return nullptr;
}

#endif  // XE_PLATFORM_LINUX

}  // namespace

namespace {

// kinect_microphone_playback_path. A window is read every 16 ms on the
// title's clock, so the recording runs at its own speed.
class KinectMicrophonesPlayback : public KinectMicrophones {
 public:
  bool Initialize(const std::filesystem::path& path) {
    std::vector<uint8_t> file;
    if (!ReadHostFile(path, file) || file.size() < 12 ||
        std::memcmp(file.data(), "RIFF", 4) ||
        std::memcmp(file.data() + 8, "WAVE", 4)) {
      return false;
    }
    bool format_fits = false;
    size_t offset = 12;
    while (offset + 8 <= file.size()) {
      const uint8_t* chunk = file.data() + offset;
      const size_t left = file.size() - offset - 8;
      const size_t size = std::min<size_t>(LoadLe32(chunk + 4), left);
      if (!std::memcmp(chunk, "fmt ", 4) && size >= 16) {
        const uint32_t channels = LoadLe32(chunk + 8) >> 16;
        const uint32_t bits = LoadLe32(chunk + 20) >> 16;
        format_fits = channels == MicrophoneWindow::kMicrophones &&
                      bits == 32 && LoadLe32(chunk + 12) == kSampleRate;
      } else if (!std::memcmp(chunk, "data", 4)) {
        samples_.resize(size / 4);
        for (size_t i = 0; i < samples_.size(); ++i) {
          samples_[i] = int32_t(LoadLe32(chunk + 8 + i * 4));
        }
      }
      offset += 8 + size + (size & 1);
    }
    windows_ = samples_.size() /
               (MicrophoneWindow::kMicrophones * MicrophoneWindow::kSamples);
    return format_fits && windows_;
  }

  std::string name() const override { return "microphone recording"; }

  bool ReadWindow(MicrophoneWindow& window) override {
    const int32_t* in = samples_.data() + next_window_ *
                                              MicrophoneWindow::kMicrophones *
                                              MicrophoneWindow::kSamples;
    next_window_ = (next_window_ + 1) % windows_;
    for (uint32_t i = 0; i < MicrophoneWindow::kSamples; ++i) {
      for (uint32_t m = 0; m < MicrophoneWindow::kMicrophones; ++m) {
        window.microphones[m][i] = *in++;
      }
    }
    AverageMicrophones(window);
    return true;
  }

 private:
  std::vector<int32_t> samples_;
  size_t windows_ = 0;
  size_t next_window_ = 0;
};

}  // namespace

std::unique_ptr<KinectMicrophones> KinectMicrophones::Open(
    apu::AudioSystem* audio_system, const std::filesystem::path& content_root,
    const std::filesystem::path& system_files_path,
    const std::vector<uint8_t>& calibration) {
  const std::string& mode = cvars::kinect_microphone;
  std::unique_ptr<KinectMicrophones> microphones;
  if (mode != "off" && !cvars::kinect_microphone_playback_path.empty()) {
    auto playback = std::make_unique<KinectMicrophonesPlayback>();
    if (playback->Initialize(cvars::kinect_microphone_playback_path)) {
      microphones = std::move(playback);
    }
  } else if (mode == "auto" || mode == "kinect") {
    microphones =
        OpenKinectMicrophones(content_root, system_files_path, calibration);
  }
  if (microphones) {
    XELOGI("Kinect: titles hear the {}", microphones->name());
  } else if (mode != "off") {
    XELOGW("Kinect: nothing to record from, so titles hear no microphones");
  }
  return microphones;
}

}  // namespace nui
}  // namespace kernel
}  // namespace xe
