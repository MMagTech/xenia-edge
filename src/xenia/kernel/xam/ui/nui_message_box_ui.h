/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_UI_NUI_MESSAGE_BOX_UI_H_
#define XENIA_KERNEL_XAM_UI_NUI_MESSAGE_BOX_UI_H_

#include <cstdint>
#include <string>
#include <vector>

#include "xenia/kernel/xam/ui/nui_panel_ui.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

// A question or a message, a title's or the system's, in the look of the Kinect
// Guide. Made and asked for its answer as MessageBoxDialog is, whose place it
// takes when Kinect is on. Grows with its text and buttons.
class NuiMessageBoxUI final : public NuiPanelUI {
 public:
  NuiMessageBoxUI(xe::ui::ImGuiDrawer* imgui_drawer,
                  xe::hid::InputSystem* input_system, std::string title,
                  std::string text, std::vector<std::string> buttons,
                  uint32_t default_button);

  uint32_t chosen_button() const { return chosen_button_; }
  // Closed with B or Escape, without choosing a button.
  bool cancelled() const { return cancelled_; }

  // Lets the hand of the Kinect player with the tracking ID (or any) choose. A
  // box comes up over whatever the player is doing, so the hand has to move
  // first.
  void EnableKinectCursor(uint32_t tracking_id) {
    NuiPanelUI::EnableKinectCursor(tracking_id,
                                   KinectCursor::Start::kAfterMove);
  }

 private:
  void Layout() override;
  void DrawPanel(ImGuiIO& io) override;
  void OnTile(int32_t id) override;
  void OnBack() override;

  std::string GetLogTitle() const override { return title_; }
  std::string GetLogText() const override;
  std::string GetLogResult() const override;

  std::string title_;
  std::string text_;
  std::vector<std::string> buttons_;
  uint32_t default_button_ = 0;
  uint32_t chosen_button_ = 0;
  bool cancelled_ = false;

  // The rest is worked out from these for the size of the window.
  float laid_out_scale_ = 0.0f;
  std::vector<std::string> title_lines_;
  std::vector<std::string> text_lines_;
  float title_size_ = 0.0f;
  float text_size_ = 0.0f;
  float text_top_ = 0.0f;
  std::vector<Rect> tiles_;
};

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_UI_NUI_MESSAGE_BOX_UI_H_
