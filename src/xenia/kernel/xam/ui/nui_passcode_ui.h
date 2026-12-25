/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_UI_NUI_PASSCODE_UI_H_
#define XENIA_KERNEL_XAM_UI_NUI_PASSCODE_UI_H_

#include <array>
#include <cstdint>
#include <string>

#include "xenia/kernel/xam/ui/nui_panel_ui.h"
#include "xenia/kernel/xam/xam.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

// Asks for a profile's pass code, with the buttons themselves as on the
// console.
class NuiPasscodeUI final : public NuiPanelUI {
 public:
  // An empty title or description gets one of ours.
  NuiPasscodeUI(xe::ui::ImGuiDrawer* imgui_drawer,
                xe::hid::InputSystem* input_system, std::string_view title,
                std::string_view description, MESSAGEBOX_RESULT* result);

  // Whether all of it was entered.
  bool SelectedSignedIn() const { return entered_ == kLength; }

 private:
  static constexpr size_t kLength = sizeof(X_XAMACCOUNTINFO::passcode);

  ~NuiPasscodeUI() override = default;

  void DrawPanel(ImGuiIO& io) override;
  void OnTile(int32_t id) override;

  std::string GetLogTitle() const override { return title_; }
  std::string GetLogResult() const override {
    return SelectedSignedIn() ? "entered" : "cancelled";
  }

  void HandleButtons();
  void Enter(uint16_t code);

  std::string title_;
  std::string description_;
  MESSAGEBOX_RESULT* result_;
  std::array<uint16_t, kLength> codes_ = {};
  size_t entered_ = 0;
  // Of each controller, with the triggers as bits after the buttons. Held since
  // before, so not pressed now.
  std::array<uint32_t, XUserMaxUserCount> held_;
  // The mouse has moved: it gets something to press.
  bool uses_mouse_ = false;
};

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_UI_NUI_PASSCODE_UI_H_
