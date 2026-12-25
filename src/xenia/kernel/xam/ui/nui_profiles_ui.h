/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_UI_NUI_PROFILES_UI_H_
#define XENIA_KERNEL_XAM_UI_NUI_PROFILES_UI_H_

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

// Who is signed in with which controller, from the Guide button's menu: signs
// profiles in and out, moves one to another controller, and makes new ones. For
// a controller or the mouse.
class NuiProfilesUI final : public NuiPanelUI {
 public:
  NuiProfilesUI(xe::ui::ImGuiDrawer* imgui_drawer,
                xe::hid::InputSystem* input_system,
                ProfileManager* profile_manager);

 private:
  enum : int32_t {
    kBack,
    kSignOut,
    kMore,
    kCreate,
    kLive,
    kFirstController,
    kFirstProfile = kFirstController + XUserMaxUserCount,
  };

  struct Profile {
    uint64_t xuid;
    std::string gamertag;
    // Where it is signed in, else XUserIndexAny.
    uint8_t user_index;
    bool live;
    std::unique_ptr<xe::ui::ImmediateTexture> picture;
  };

  ~NuiProfilesUI() override;

  void DrawPanel(ImGuiIO& io) override;
  void OnTile(int32_t id) override;
  void OnBack() override;
  void OnUncovered() override { LoadProfiles(); }

  std::string GetLogTitle() const override { return "Profiles"; }

  void LoadProfiles();
  // Who is signed in there, null for nobody.
  const Profile* GetSignedIn(uint8_t user_index) const;
  // The one to sign out: the last one selected, else the first there is.
  const Profile* GetToSignOut() const;
  // With the controller it was chosen with, or asks which one is in question.
  void ChooseProfile(size_t index);
  void DrawProfiles(const Rect& area);
  void DrawControllers(const Rect& area);
  // The tiles under the profiles or controllers.
  Rect LowerTile(const Rect& area, size_t index, size_t count) const;

  ProfileManager* profile_manager_;
  std::vector<Profile> profiles_;
  size_t first_shown_ = 0;
  size_t last_selected_ = 0;
  // The page that asks for a controller, and the profile it is for.
  bool asks_controller_ = false;
  size_t asked_for_ = 0;
};

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_UI_NUI_PROFILES_UI_H_
