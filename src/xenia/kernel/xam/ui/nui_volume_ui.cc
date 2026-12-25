/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/ui/nui_volume_ui.h"

#include <algorithm>
#include <cmath>

#include "third_party/fmt/include/fmt/format.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

NuiVolumeUI::NuiVolumeUI(xe::ui::ImGuiDrawer* imgui_drawer,
                         xe::hid::InputSystem* input_system,
                         std::function<uint32_t()> get,
                         std::function<void(uint32_t)> set)
    : NuiPanelUI(imgui_drawer, input_system, ImVec2(700.0f, 330.0f)),
      get_(std::move(get)),
      set_(std::move(set)) {}

void NuiVolumeUI::DrawPanel(ImGuiIO& io) {
  constexpr int32_t kStep = 5;
  const Rect track = {112.0f, 164.0f, 448.0f, 20.0f};
  const int32_t volume = int32_t(std::min(get_(), 100u));
  int32_t wanted = volume;
  for (const auto& [key, step] :
       {std::pair{ImGuiKey_LeftArrow, -kStep},
        std::pair{ImGuiKey_GamepadDpadLeft, -kStep},
        std::pair{ImGuiKey_GamepadLStickLeft, -kStep},
        std::pair{ImGuiKey_RightArrow, kStep},
        std::pair{ImGuiKey_GamepadDpadRight, kStep},
        std::pair{ImGuiKey_GamepadLStickRight, kStep}}) {
    if (ImGui::IsKeyPressed(key)) {
      // On to the next step where a mouse has left it between two.
      wanted = step < 0 ? (volume - 1) / kStep * kStep
                        : (volume / kStep + 1) * kStep;
    }
  }
  wanted += int32_t(io.MouseWheel) * kStep;

  // Easier to hit than what is drawn of it.
  ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
  PlaceItem(0, {track.x - 14.0f, track.y - 20.0f, track.width + 28.0f, 60.0f});
  if (ImGui::IsItemActive()) {
    const float left = At(track.x, 0.0f).x;
    wanted = int32_t(
        std::lround((io.MousePos.x - left) * 100.0f / (track.width * scale())));
  }
  ImGui::PopItemFlag();
  wanted = std::clamp(wanted, 0, 100);
  if (wanted != volume) {
    set_(uint32_t(wanted));
    changed_ = true;
  }

  WriteText(kMargin, 28.0f, 32.0f, kTextColor, "Volume");
  WriteText(kMargin, 80.0f, 22.0f, kQuietTextColor,
            "Left and right to change it.");
  DrawIcon(Icon::kVolume, 64.0f, track.y + 10.0f, 56.0f, kTextColor);
  const float filled = track.width * float(wanted) / 100.0f;
  DrawRect(track, IM_COL32(0xA6, 0xAD, 0xB2, 0xFF));
  DrawRect({track.x, track.y, filled, track.height}, kGreen);
  DrawTileBack({track.x + filled - 14.0f, track.y - 14.0f, 28.0f, 48.0f}, true);
  WriteTextRight(panel_size().x - kMargin, track.y - 8.0f, 34.0f, kTextColor,
                 fmt::format("{}%", wanted));
  DrawButtonHelp(panel_size().y - 48.0f, {{"B", "Back"}});
}

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe
