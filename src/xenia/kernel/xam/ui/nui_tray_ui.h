/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_UI_NUI_TRAY_UI_H_
#define XENIA_KERNEL_XAM_UI_NUI_TRAY_UI_H_

#include <string>

#include "xenia/kernel/xam/ui/nui_panel_ui.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

// What the dashboard's "Open Tray" brings up with Kinect on. The computer's own
// file window, in which a disc is picked, takes only a keyboard and a mouse, so
// it opens only once it is asked for here.
class NuiTrayUI final : public NuiPanelUI {
 public:
  NuiTrayUI(xe::ui::ImGuiDrawer* imgui_drawer,
            xe::hid::InputSystem* input_system);

  // Whether the file window was chosen, rather than going back.
  bool browse() const { return browse_; }

 private:
  enum : int32_t { kBack, kBrowse };

  ~NuiTrayUI() override = default;

  void DrawPanel(ImGuiIO& io) override;
  void OnTile(int32_t id) override;

  std::string GetLogTitle() const override { return "Open Tray"; }

  bool browse_ = false;
};

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_UI_NUI_TRAY_UI_H_
