/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/ui/nui_passcode_ui.h"

#include <cstring>

#include "xenia/hid/input_system.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

namespace {

constexpr uint32_t kLeftTrigger = 1u << 16;
constexpr uint32_t kRightTrigger = 1u << 17;

struct CodeButton {
  uint32_t mask;
  uint16_t code;
  const char* label;
  // None for those a keyboard hasn't got.
  ImGuiKey key = ImGuiKey_None;
};
constexpr CodeButton kButtons[] = {
    {hid::X_INPUT_GAMEPAD_X, X_BUTTON_PASSCODE, "X", ImGuiKey_X},
    {hid::X_INPUT_GAMEPAD_Y, Y_BUTTON_PASSCODE, "Y", ImGuiKey_Y},
    {hid::X_INPUT_GAMEPAD_LEFT_SHOULDER, LEFT_BUMPER_PASSCODE, "LB"},
    {hid::X_INPUT_GAMEPAD_RIGHT_SHOULDER, RIGHT_BUMPER_PASSCODE, "RB"},
    {kLeftTrigger, LEFT_TRIGGER_PASSCODE, "LT"},
    {kRightTrigger, RIGHT_TRIGGER_PASSCODE, "RT"},
    {hid::X_INPUT_GAMEPAD_DPAD_UP, DPAD_UP_PASSCODE, "Up", ImGuiKey_UpArrow},
    {hid::X_INPUT_GAMEPAD_DPAD_DOWN, DPAD_DOWN_PASSCODE, "Down",
     ImGuiKey_DownArrow},
    {hid::X_INPUT_GAMEPAD_DPAD_LEFT, DPAD_LEFT_PASSCODE, "Left",
     ImGuiKey_LeftArrow},
    {hid::X_INPUT_GAMEPAD_DPAD_RIGHT, DPAD_RIGHT_PASSCODE, "Right",
     ImGuiKey_RightArrow},
};

}  // namespace

NuiPasscodeUI::NuiPasscodeUI(xe::ui::ImGuiDrawer* imgui_drawer,
                             xe::hid::InputSystem* input_system,
                             std::string_view title,
                             std::string_view description,
                             MESSAGEBOX_RESULT* result)
    : NuiPanelUI(imgui_drawer, input_system, ImVec2(700.0f, 400.0f)),
      title_(title.empty() ? "Enter pass code" : title),
      description_(description.empty() ? "Press the four buttons of your code."
                                       : description),
      result_(result) {
  std::memset(result_, 0, sizeof(*result_));
  held_.fill(UINT32_MAX);
}

void NuiPasscodeUI::Enter(uint16_t code) {
  if (IsClosing() || entered_ >= kLength) {
    return;
  }
  codes_[entered_++] = code;
  if (entered_ < kLength) {
    return;
  }
  // All at once, so another dialog's result isn't written over.
  for (size_t i = 0; i < kLength; ++i) {
    result_->Passcode[i] = codes_[i];
  }
  ClosePanel();
}

void NuiPasscodeUI::OnTile(int32_t id) {
  if (id >= 0 && size_t(id) < std::size(kButtons)) {
    Enter(kButtons[id].code);
  }
}

void NuiPasscodeUI::HandleButtons() {
  constexpr uint8_t kTriggerPressed = 128;
  for (uint32_t i = 0; input_system_ && i < XUserMaxUserCount; ++i) {
    hid::X_INPUT_STATE state;
    uint32_t buttons = 0;
    if (input_system_->GetStateForUI(i, 1, &state) == X_ERROR_SUCCESS) {
      buttons = state.gamepad.buttons;
      buttons |=
          state.gamepad.left_trigger >= kTriggerPressed ? kLeftTrigger : 0;
      buttons |=
          state.gamepad.right_trigger >= kTriggerPressed ? kRightTrigger : 0;
    }
    const uint32_t pressed = buttons & ~held_[i];
    held_[i] = buttons;
    for (const CodeButton& button : kButtons) {
      if (pressed & button.mask) {
        Enter(button.code);
      }
    }
  }
  for (const CodeButton& button : kButtons) {
    if (button.key != ImGuiKey_None && ImGui::IsKeyPressed(button.key, false)) {
      Enter(button.code);
    }
  }
}

void NuiPasscodeUI::DrawPanel(ImGuiIO& io) {
  HandleButtons();
  const float width = panel_size().x - 2.0f * kMargin;
  WriteText(kMargin, 28.0f, 32.0f, kTextColor, Shortened(title_, 32.0f, width));
  WriteTextWrapped(kMargin, 80.0f, width, 22.0f, kQuietTextColor, description_,
                   2);
  constexpr float kGap = 12.0f;
  const float cell = (width - kGap * float(kLength - 1)) / float(kLength);
  for (size_t i = 0; i < kLength; ++i) {
    const Rect rect = {kMargin + float(i) * (cell + kGap), 150.0f, cell,
                       120.0f};
    if (i == entered_) {
      DrawTileBack(rect, true);
      continue;
    }
    DrawRect(rect, IM_COL32(255, 255, 255, 150));
    if (i < entered_) {
      ImGui::GetWindowDrawList()->AddCircleFilled(
          At(rect.x + cell * 0.5f, rect.y + 60.0f), 23.0f * scale(), kTextColor,
          48);
    }
  }

  uses_mouse_ |= io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f;
  if (uses_mouse_) {
    // Only for the mouse: the directions are part of a code.
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    constexpr float kButtonGap = 6.0f;
    constexpr size_t kCount = std::size(kButtons);
    const float button_width =
        (width - kButtonGap * float(kCount - 1)) / float(kCount);
    for (size_t i = 0; i < kCount; ++i) {
      const Rect rect = {kMargin + float(i) * (button_width + kButtonGap),
                         286.0f, button_width, 40.0f};
      const bool pressed = PlaceItem(int32_t(i), rect);
      DrawTileBack(rect, false, ImGui::IsItemHovered());
      const float text =
          TextWidth(18.0f * scale(), kButtons[i].label) / scale();
      WriteText(rect.x + (button_width - text) * 0.5f, rect.y + 11.0f, 18.0f,
                IM_COL32_WHITE, kButtons[i].label);
      if (pressed) {
        OnTile(int32_t(i));
      }
    }
    ImGui::PopItemFlag();
  } else {
    WriteText(kMargin, 296.0f, 19.0f, kQuietTextColor,
              "X, Y, the bumpers, the triggers and the direction pad count");
  }
  DrawButtonHelp(352.0f, {{"B", "Back"}});
}

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe
