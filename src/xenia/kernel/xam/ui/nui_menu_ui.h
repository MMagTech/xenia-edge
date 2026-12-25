/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_UI_NUI_MENU_UI_H_
#define XENIA_KERNEL_XAM_UI_NUI_MENU_UI_H_

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "xenia/kernel/xam/ui/nui_panel_ui.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

// The menu of the Guide button and the right mouse button: what a player needs
// on the first page, the technical entries on a second one behind "More". For a
// controller or the mouse; a hand has the Kinect Guide.
class NuiMenuUI final : public NuiPanelUI {
 public:
  struct Item {
    Icon icon = Icon::kNone;
    std::string label;
    // Done once the menu has closed, or at once and with the menu staying for
    // something switched on and off. Without one it only closes.
    std::function<void()> action;
    // Of something switched on and off.
    std::function<bool()> is_on;
    // In the corner, where there is nothing to switch.
    std::string state;
  };

  NuiMenuUI(xe::ui::ImGuiDrawer* imgui_drawer,
            xe::hid::InputSystem* input_system, std::vector<Item> items,
            std::vector<Item> more_items, const std::optional<Player>& player);

  // Opens at the entry with that label, on its page, if it is there.
  void StartAt(std::string_view label);
  // From whichever page. UI thread.
  void CloseMenu() {
    page_ = 0;
    RequestClose();
  }
  // Null for none: what was chosen, for the close callback to do.
  const std::function<void()>& action() const { return action_; }
  // Its label.
  const std::string& chosen() const { return chosen_; }

 private:
  // On each page in its place after the items.
  enum : int32_t { kSwitchPage = 100, kPageIds = 1000 };

  ~NuiMenuUI() override;

  void DrawPanel(ImGuiIO& io) override;
  void OnTile(int32_t id) override;
  void OnBack() override;

  std::string GetLogTitle() const override { return "Guide"; }
  std::string GetLogResult() const override {
    return chosen_.empty() ? "closed" : chosen_ + " chosen";
  }

  // Whether a controller's Guide button was just pressed, which closes it.
  bool IsGuidePressed();

  std::vector<Item> pages_[2];
  int32_t page_ = 0;
  // Of each controller. Held at first: it may be what opened the menu.
  std::array<bool, XUserMaxUserCount> guide_held_ = {true, true, true, true};
  std::string chosen_;
  std::function<void()> action_;

  bool has_player_ = false;
  std::string gamertag_;
  uint32_t gamerscore_ = 0;
  std::unique_ptr<xe::ui::ImmediateTexture> picture_;
};

}  // namespace ui

// What the menu shows and opens of the system's, in xam_ui.cc. UI thread.
// Who it shows: the profile signed in at user_index, else the first one signed
// in, which user_index is set to. has_achievements: in the running title.
std::optional<ui::NuiPanelUI::Player> xeXamGetGuidePlayer(
    uint32_t& user_index, bool& has_achievements);
// closed: once the player has closed the screen. Not called when it doesn't
// open, or goes with the title.
void xeXamShowAchievementsFromHost(uint32_t user_index,
                                   std::function<void()> closed);
bool xeXamCanShowTunerFromHost();
void xeXamShowTunerFromHost(std::function<void()> closed);

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_UI_NUI_MENU_UI_H_
