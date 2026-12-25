/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_UI_NUI_ACHIEVEMENTS_UI_H_
#define XENIA_KERNEL_XAM_UI_NUI_ACHIEVEMENTS_UI_H_

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "xenia/kernel/xam/achievement_manager.h"
#include "xenia/kernel/xam/ui/nui_panel_ui.h"
#include "xenia/kernel/xam/user_tracker.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

// A title's achievements. For a Kinect player: the list in the middle, what
// moves it to the sides, away from where a hand is in front of the body, which
// is where tracking shakes most. By controller only: the list alone.
class NuiAchievementsUI final : public NuiPanelUI {
 public:
  NuiAchievementsUI(xe::ui::ImGuiDrawer* imgui_drawer,
                    xe::hid::InputSystem* input_system,
                    const TitleInfo& title_info, const UserProfile* profile);

 private:
  enum : int32_t { kBack, kShowLocked, kUp, kDown, kFirstRow };

  ~NuiAchievementsUI() override;

  void DrawPanel(ImGuiIO& io) override;
  void OnTile(int32_t id) override;

  std::string GetLogTitle() const override { return "Achievements"; }

  // Moves the list for the frame, for a hand, a wheel or a controller's stick.
  void Scroll(ImGuiIO& io, float view_height);
  void DrawEntry(const Achievement& entry, float x, float y, float width);
  // What a player may see of it now.
  ListRow GetRow(const Achievement& entry) const;

  std::string title_name_;
  std::string summary_;
  // The unlocked ones first.
  std::vector<Achievement> achievements_;
  std::map<uint32_t, std::unique_ptr<xe::ui::ImmediateTexture>> icons_;

  bool show_locked_ = false;
  // How far down the list is, and where it is going, in the layout's units.
  float scroll_ = 0.0f;
  float scroll_target_ = 0.0f;
};

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_UI_NUI_ACHIEVEMENTS_UI_H_
