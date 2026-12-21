/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/test_input_script.h"

#include <chrono>
#include <cstdio>
#include <deque>
#include <mutex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "xenia/base/cvar.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/base/string.h"
#include "xenia/ui/virtual_key.h"
#include "xenia/xbox.h"

DEFINE_path(
    test_input_script, "",
    "For tests only: a file of controller input to play as user 0's "
    "controller, for runs with nobody there. Each line is 'WAIT_MS BUTTONS "
    "[HOLD_MS]': wait, then hold BUTTONS for HOLD_MS (150 if not given). "
    "BUTTONS are names joined by +: A B X Y START BACK LB RB LT RT LS RS UP "
    "DOWN LEFT RIGHT, or the sticks pushed all the way LUP LDOWN LLEFT LRIGHT "
    "RUP RDOWN RLEFT RRIGHT, or - for none. 'WAIT_MS MARK text' only writes "
    "the text to the log. Lines added to the file as it plays are played "
    "too. Empty: off.",
    "HID");

namespace xe {
namespace kernel {
namespace xam {

namespace {

using Clock = std::chrono::steady_clock;

// Input flag of system callers, which go on hearing the real controllers.
constexpr uint32_t kInputFlagSystem = 0x80000000;

// One line of the file.
struct Step {
  uint32_t wait_ms = 0;
  uint32_t hold_ms = 150;
  hid::X_INPUT_GAMEPAD pad = {};
  std::vector<ui::VirtualKey> keys;
  // The buttons as written, or a MARK line's text.
  std::string text;
  bool is_mark = false;
};

bool AddButton(const std::string& name, Step& step) {
  using VK = ui::VirtualKey;
  static const struct {
    const char* name;
    uint16_t bit;
    VK key;
  } kButtons[] = {
      {"A", hid::X_INPUT_GAMEPAD_A, VK::kXInputPadA},
      {"B", hid::X_INPUT_GAMEPAD_B, VK::kXInputPadB},
      {"X", hid::X_INPUT_GAMEPAD_X, VK::kXInputPadX},
      {"Y", hid::X_INPUT_GAMEPAD_Y, VK::kXInputPadY},
      {"START", hid::X_INPUT_GAMEPAD_START, VK::kXInputPadStart},
      {"BACK", hid::X_INPUT_GAMEPAD_BACK, VK::kXInputPadBack},
      {"LB", hid::X_INPUT_GAMEPAD_LEFT_SHOULDER, VK::kXInputPadLShoulder},
      {"RB", hid::X_INPUT_GAMEPAD_RIGHT_SHOULDER, VK::kXInputPadRShoulder},
      {"LS", hid::X_INPUT_GAMEPAD_LEFT_THUMB, VK::kXInputPadLThumbPress},
      {"RS", hid::X_INPUT_GAMEPAD_RIGHT_THUMB, VK::kXInputPadRThumbPress},
      {"UP", hid::X_INPUT_GAMEPAD_DPAD_UP, VK::kXInputPadDpadUp},
      {"DOWN", hid::X_INPUT_GAMEPAD_DPAD_DOWN, VK::kXInputPadDpadDown},
      {"LEFT", hid::X_INPUT_GAMEPAD_DPAD_LEFT, VK::kXInputPadDpadLeft},
      {"RIGHT", hid::X_INPUT_GAMEPAD_DPAD_RIGHT, VK::kXInputPadDpadRight},
  };
  static const struct {
    const char* name;
    be<int16_t> hid::X_INPUT_GAMEPAD::* axis;
    int16_t value;
    VK key;
  } kSticks[] = {
      {"LUP", &hid::X_INPUT_GAMEPAD::thumb_ly, 32767, VK::kXInputPadLThumbUp},
      {"LDOWN", &hid::X_INPUT_GAMEPAD::thumb_ly, -32767,
       VK::kXInputPadLThumbDown},
      {"LLEFT", &hid::X_INPUT_GAMEPAD::thumb_lx, -32767,
       VK::kXInputPadLThumbLeft},
      {"LRIGHT", &hid::X_INPUT_GAMEPAD::thumb_lx, 32767,
       VK::kXInputPadLThumbRight},
      {"RUP", &hid::X_INPUT_GAMEPAD::thumb_ry, 32767, VK::kXInputPadRThumbUp},
      {"RDOWN", &hid::X_INPUT_GAMEPAD::thumb_ry, -32767,
       VK::kXInputPadRThumbDown},
      {"RLEFT", &hid::X_INPUT_GAMEPAD::thumb_rx, -32767,
       VK::kXInputPadRThumbLeft},
      {"RRIGHT", &hid::X_INPUT_GAMEPAD::thumb_rx, 32767,
       VK::kXInputPadRThumbRight},
  };
  for (const auto& button : kButtons) {
    if (name == button.name) {
      step.pad.buttons = uint16_t(step.pad.buttons | button.bit);
      step.keys.push_back(button.key);
      return true;
    }
  }
  for (const auto& stick : kSticks) {
    if (name == stick.name) {
      step.pad.*stick.axis = stick.value;
      step.keys.push_back(stick.key);
      return true;
    }
  }
  if (name == "LT") {
    step.pad.left_trigger = 0xFF;
    step.keys.push_back(VK::kXInputPadLTrigger);
    return true;
  }
  if (name == "RT") {
    step.pad.right_trigger = 0xFF;
    step.keys.push_back(VK::kXInputPadRTrigger);
    return true;
  }
  return name == "-";
}

}  // namespace

struct TestInputScript::Impl {
  std::mutex mutex;
  long read_offset = 0;
  Clock::time_point last_read;
  std::deque<Step> steps;
  // The step being held, if holding.
  Step current;
  bool holding = false;
  Clock::time_point hold_end;
  // From when the next step's wait counts.
  Clock::time_point wait_start = Clock::now();
  std::deque<hid::X_INPUT_KEYSTROKE> keystrokes;
  uint32_t packet_number = 1;

  // Reads the lines the file has gained since the last look.
  void ReadFile() {
    FILE* file = xe::filesystem::OpenFile(cvars::test_input_script, "rb");
    if (!file) {
      return;
    }
    std::fseek(file, 0, SEEK_END);
    const long size = std::ftell(file);
    if (size > read_offset) {
      std::string data(size_t(size - read_offset), '\0');
      std::fseek(file, read_offset, SEEK_SET);
      data.resize(std::fread(data.data(), 1, data.size(), file));
      // Whole lines only: one still being written waits.
      const size_t end = data.rfind('\n');
      if (end != std::string::npos) {
        read_offset += long(end + 1);
        std::istringstream lines(data.substr(0, end + 1));
        for (std::string line; std::getline(lines, line);) {
          ParseLine(line);
        }
      }
    }
    std::fclose(file);
  }

  void ParseLine(const std::string& line) {
    std::istringstream words(line);
    std::string first;
    if (!(words >> first) || first[0] == '#') {
      return;
    }
    Step step;
    words.clear();
    words.seekg(0);
    std::string buttons;
    if (!(words >> step.wait_ms >> buttons)) {
      XELOGW("Test input: can't read '{}'", line);
      return;
    }
    if (buttons == "MARK") {
      step.is_mark = true;
      std::getline(words >> std::ws, step.text);
    } else {
      uint32_t hold_ms;
      if (words >> hold_ms) {
        step.hold_ms = hold_ms;
      }
      std::istringstream names(buttons);
      for (std::string name; std::getline(names, name, '+');) {
        if (!AddButton(name, step)) {
          XELOGW("Test input: no button {} in '{}'", name, line);
          return;
        }
      }
      step.text = buttons;
    }
    steps.push_back(std::move(step));
  }

  void AddKeystrokes(uint16_t flags) {
    for (ui::VirtualKey key : current.keys) {
      hid::X_INPUT_KEYSTROKE keystroke = {};
      keystroke.virtual_key = uint16_t(key);
      keystroke.flags = flags;
      keystrokes.push_back(keystroke);
    }
  }

  // Brings the controller to where it is by now. Called with every read: the
  // script waits for a title that doesn't look at its controller.
  void Update() {
    const auto now = Clock::now();
    if (now - last_read >= std::chrono::milliseconds(100)) {
      last_read = now;
      ReadFile();
    }
    if (holding) {
      if (now < hold_end) {
        return;
      }
      holding = false;
      ++packet_number;
      AddKeystrokes(hid::X_INPUT_KEYSTROKE_KEYUP);
      wait_start = now;
    }
    if (steps.empty()) {
      // A line added later waits from when it's read.
      wait_start = now;
      return;
    }
    if (now < wait_start + std::chrono::milliseconds(steps.front().wait_ms)) {
      return;
    }
    current = std::move(steps.front());
    steps.pop_front();
    if (current.is_mark) {
      XELOGI("Test input: mark {}", current.text);
      wait_start = now;
      return;
    }
    XELOGI("Test input: {} for {} ms", current.text, current.hold_ms);
    holding = true;
    hold_end = now + std::chrono::milliseconds(current.hold_ms);
    ++packet_number;
    AddKeystrokes(hid::X_INPUT_KEYSTROKE_KEYDOWN);
  }
};

TestInputScript::TestInputScript() : impl_(std::make_unique<Impl>()) {
  XELOGI("Test input: playing {}",
         xe::strip_pii(xe::path_to_utf8(cvars::test_input_script)));
}

TestInputScript* TestInputScript::For(uint32_t user_index, uint32_t flags) {
  if (cvars::test_input_script.empty() || (flags & kInputFlagSystem)) {
    return nullptr;
  }
  if (user_index != 0 && (user_index & XUserIndexAny) != XUserIndexAny &&
      !(flags & hid::X_INPUT_FLAG_ANY_USER)) {
    return nullptr;
  }
  // Leaked, as guest threads may still read as the process ends.
  static TestInputScript* const script = new TestInputScript();
  return script;
}

void TestInputScript::GetCapabilities(hid::X_INPUT_CAPABILITIES_EX* caps) {
  caps->type = hid::XINPUT_DEVTYPE_GAMEPAD;
  caps->sub_type = hid::XINPUT_DEVSUBTYPE_GAMEPAD;
  caps->gamepad.buttons = 0xF3FF;
  caps->gamepad.left_trigger = 0xFF;
  caps->gamepad.right_trigger = 0xFF;
  caps->gamepad.thumb_lx = int16_t(0xFFC0);
  caps->gamepad.thumb_ly = int16_t(0xFFC0);
  caps->gamepad.thumb_rx = int16_t(0xFFC0);
  caps->gamepad.thumb_ry = int16_t(0xFFC0);
}

bool TestInputScript::GetKeystroke(hid::X_INPUT_KEYSTROKE* keystroke) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  impl_->Update();
  if (impl_->keystrokes.empty()) {
    return false;
  }
  *keystroke = impl_->keystrokes.front();
  impl_->keystrokes.pop_front();
  return true;
}

void TestInputScript::GetState(hid::X_INPUT_STATE* state) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  impl_->Update();
  state->packet_number = impl_->packet_number;
  state->gamepad = impl_->holding ? impl_->current.pad : hid::X_INPUT_GAMEPAD{};
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe
