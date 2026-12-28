/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/ui/nui_tray_ui.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

NuiTrayUI::NuiTrayUI(xe::ui::ImGuiDrawer* imgui_drawer,
                     xe::hid::InputSystem* input_system)
    : NuiPanelUI(imgui_drawer, input_system, ImVec2(kSmallSize.x, 400.0f)) {
  // Any player's hand. It comes from the dashboard's own tile, so it has to
  // move first.
  EnableKinectCursor(0, KinectCursor::Start::kAfterMove);
}

void NuiTrayUI::OnTile(int32_t id) {
  if (IsClosing()) {
    return;
  }
  browse_ = id == kBrowse;
  ClosePanel();
}

void NuiTrayUI::DrawPanel(ImGuiIO& io) {
  constexpr float kTileTop = 150.0f;
  constexpr float kTileHeight = 170.0f;
  WriteText(kMargin, 28.0f, 32.0f, kTextColor, "Open Tray");
  WriteText(kMargin, 84.0f, 22.0f, kQuietTextColor,
            "Games are files here, not discs.");
  const float width = (panel_size().x - 2.0f * kMargin - kTileGap) * 0.5f;
  DrawTile(kBack, {kMargin, kTileTop, width, kTileHeight},
           {.icon = Icon::kBack, .label = "Back"});
  DrawTile(kBrowse, {kMargin + width + kTileGap, kTileTop, width, kTileHeight},
           {.icon = Icon::kDisc,
            .label = "Browse files",
            .note = "Keyboard or mouse",
            .keyboard_only = true});
  ImVec2 hand;
  if (kinect_cursor().GetPosition(hand)) {
    DrawSmallHelp("Hold your hand over a button to choose it");
  } else {
    DrawButtonHelp(panel_size().y - 48.0f, {{"A", "Choose"}, {"B", "Back"}});
  }
}

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe
