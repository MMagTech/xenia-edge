/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// Kinect sign-in started by dcwestra (https://github.com/dcwestra/xenia-edge).

#ifndef XENIA_KERNEL_XAM_UI_NUI_SIGNIN_UI_H_
#define XENIA_KERNEL_XAM_UI_NUI_SIGNIN_UI_H_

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

// The sign-in for one player. With Kinect a player picks their own profile with
// their hand, as on the console, and is signed in beside whoever is already.
// Making a profile takes typing its gamertag, which a hand can't, so only a
// controller is offered it.
class NuiSigninUI final : public NuiPanelUI {
 public:
  // back_label: of the tile that closes it without signing in. user_index: of
  // the controller the profile is for, in place of whoever it had, else
  // XUserIndexAny.
  NuiSigninUI(xe::ui::ImGuiDrawer* imgui_drawer,
              xe::hid::InputSystem* input_system,
              ProfileManager* profile_manager, std::string back_label,
              uint8_t user_index = XUserIndexAny);

  // The user index signed in, or XUserIndexAny.
  uint8_t signed_in_user() const { return signed_in_user_; }

 private:
  // As kinect_dialog_auto_buttons has them: 0, which is no tile, keeps whoever
  // is signed in, 1 closes, 2 on are the profiles.
  enum : int32_t { kKeep, kBack, kFirstProfile, kCreate = 1000, kMore };

  struct Profile {
    uint64_t xuid;
    std::string gamertag;
    bool signed_in;
    std::unique_ptr<xe::ui::ImmediateTexture> picture;
  };

  ~NuiSigninUI() override;

  void DrawPanel(ImGuiIO& io) override;
  void OnTile(int32_t id) override;
  void OnUncovered() override { LoadProfiles(); }

  std::string GetLogTitle() const override { return "Kinect sign-in"; }
  std::string GetLogResult() const override;

  void LoadProfiles();
  bool CanCreate() const { return !kinect_cursor().enabled(); }
  // For a hand: where the profile is signed in already, else in a free place,
  // never in another player's.
  void SignIn(uint64_t xuid);

  ProfileManager* profile_manager_;
  std::string back_label_;
  uint8_t user_index_;
  std::vector<Profile> profiles_;
  size_t first_shown_ = 0;
  uint8_t signed_in_user_ = XUserIndexAny;
};

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_UI_NUI_SIGNIN_UI_H_
