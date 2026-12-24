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

// The Kinect sign-in: a player picks their own profile with their hand, as on
// the console, and is signed in beside whoever is already. Making a profile
// takes typing its gamertag, which a hand can't, so it isn't offered.
class NuiSigninUI final : public NuiPanelUI {
 public:
  // back_label: of the tile that closes it without signing in.
  NuiSigninUI(xe::ui::ImGuiDrawer* imgui_drawer,
              xe::hid::InputSystem* input_system,
              ProfileManager* profile_manager, std::string back_label);

  // The user index signed in, or XUserIndexAny.
  uint8_t signed_in_user() const { return signed_in_user_; }

 private:
  // As kinect_dialog_auto_buttons has them: 1 closes, 2 on are the profiles.
  enum : int32_t { kMore, kBack, kFirstProfile };

  struct Profile {
    uint64_t xuid;
    std::string gamertag;
    bool signed_in;
    std::unique_ptr<xe::ui::ImmediateTexture> picture;
  };

  ~NuiSigninUI() override;

  void DrawPanel(ImGuiIO& io) override;
  void OnTile(int32_t id) override;

  std::string GetLogTitle() const override { return "Kinect sign-in"; }
  std::string GetLogResult() const override;

  // Where the profile is signed in already, else in a free place, never in
  // another player's.
  void SignIn(uint64_t xuid);

  ProfileManager* profile_manager_;
  std::string back_label_;
  std::vector<Profile> profiles_;
  size_t first_shown_ = 0;
  uint8_t signed_in_user_ = XUserIndexAny;
};

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_UI_NUI_SIGNIN_UI_H_
