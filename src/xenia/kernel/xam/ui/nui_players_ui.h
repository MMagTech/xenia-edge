/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_UI_NUI_PLAYERS_UI_H_
#define XENIA_KERNEL_XAM_UI_NUI_PLAYERS_UI_H_

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "xenia/kernel/xam/profile_manager.h"
#include "xenia/kernel/xam/ui/nui_panel_ui.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

// The sign-in for a title that asks for several players: each takes a place
// with their own controller and picks their profile there. The mouse can do all
// of it, and a keyboard counts as the first controller.
class NuiPlayersUI final : public NuiPanelUI {
 public:
  // players: the places there are, 4 at the most.
  NuiPlayersUI(xe::ui::ImGuiDrawer* imgui_drawer,
               xe::hid::InputSystem* input_system,
               ProfileManager* profile_manager, uint32_t players);

 private:
  enum : int32_t { kStart, kCreate, kBack, kFirstPlace };

  struct Profile {
    uint64_t xuid;
    std::string gamertag;
    std::unique_ptr<xe::ui::ImmediateTexture> picture;
  };
  struct Place {
    // The controller, XUserIndexAny while the place is free.
    uint8_t user_index = XUserIndexAny;
    uint64_t xuid = 0;
    bool ready = false;
  };

  ~NuiPlayersUI() override;

  void DrawPanel(ImGuiIO& io) override;
  void OnTile(int32_t id) override;
  void OnBack() override;
  void OnUncovered() override;

  std::string GetLogTitle() const override { return "Sign in"; }
  std::string GetLogResult() const override;

  void LoadProfiles();
  Place* FindPlace(uint8_t user_index);
  // The next profile that no other place has, going up or down from the one the
  // place has. False if there is none.
  bool PickProfile(Place& place, int32_t direction);
  void TakePlace(Place& place, uint8_t user_index);
  // The buttons of each controller for itself.
  void HandleControllers();
  void Press(uint8_t user_index);
  bool AnyTaken() const;
  bool AllReady() const;
  void SignIn();

  ProfileManager* profile_manager_;
  std::vector<Profile> profiles_;
  std::vector<Place> places_;
  // Held since before, so not pressed now.
  std::array<uint16_t, XUserMaxUserCount> held_;
  std::string note_;
  bool signed_in_ = false;
};

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_UI_NUI_PLAYERS_UI_H_
