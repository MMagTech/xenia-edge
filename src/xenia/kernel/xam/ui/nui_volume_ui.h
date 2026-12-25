/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_UI_NUI_VOLUME_UI_H_
#define XENIA_KERNEL_XAM_UI_NUI_VOLUME_UI_H_

#include <cstdint>
#include <functional>
#include <string>

#include "xenia/kernel/xam/ui/nui_panel_ui.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

// The volume of everything the emulator plays.
class NuiVolumeUI final : public NuiPanelUI {
 public:
  // Percentages.
  NuiVolumeUI(xe::ui::ImGuiDrawer* imgui_drawer,
              xe::hid::InputSystem* input_system, std::function<uint32_t()> get,
              std::function<void(uint32_t)> set);

  // Whether there is something to save.
  bool changed() const { return changed_; }

 private:
  ~NuiVolumeUI() override = default;

  void DrawPanel(ImGuiIO& io) override;
  void OnTile(int32_t id) override {}

  std::string GetLogTitle() const override { return "Volume"; }

  std::function<uint32_t()> get_;
  std::function<void(uint32_t)> set_;
  bool changed_ = false;
};

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_UI_NUI_VOLUME_UI_H_
