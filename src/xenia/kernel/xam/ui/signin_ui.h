/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// Kinect parts started by dcwestra (https://github.com/dcwestra/xenia-edge).

#ifndef XENIA_KERNEL_XAM_UI_SIGNIN_UI_H_
#define XENIA_KERNEL_XAM_UI_SIGNIN_UI_H_

#include "xenia/kernel/xam/profile_manager.h"
#include "xenia/kernel/xam/xam_ui.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

class SigninUI final : public XamGamepadDialog {
 public:
  SigninUI(xe::ui::ImGuiDrawer* imgui_drawer,
           xe::hid::InputSystem* input_system, ProfileManager* profile_manager,
           uint32_t last_used_slot, uint32_t users_needed);

  ~SigninUI() = default;

  // For a Kinect player: their hand can choose their own profile, OK or
  // Cancel. Held items: 0 OK, 1 Cancel, 2 on the profiles in turn.
  void EnableKinectCursor(uint32_t tracking_id, bool fresh_hover_only = false) {
    kinect_cursor_.Enable(tracking_id, fresh_hover_only);
  }
  // Making a profile takes typing its gamertag, which a hand can't.
  void HideCreateProfile() { show_create_profile_ = false; }
  // The user index signed in with OK, or XUserIndexAny.
  uint8_t signed_in_user() const { return signed_in_user_; }

 private:
  void SignIn();
  // Signs the Kinect player in as the profile: where it's signed in already,
  // else in a free place, never in another player's.
  void SignInKinectPlayer(uint64_t xuid);

  void OnDraw(ImGuiIO& io) override;

  void ReloadProfiles(bool first_draw);

  const std::map<uint8_t, std::string> slot_data_ = {
      {0, "Slot 0"}, {1, "Slot 1"}, {2, "Slot 2"}, {3, "Slot 3"}};

  ProfileManager* profile_manager_ = nullptr;

  bool has_opened_ = false;
  std::string title_;
  uint32_t users_needed_ = 1;
  uint32_t last_user_ = 0;

  std::vector<std::pair<uint64_t, std::string>> profile_data_;
  uint8_t chosen_slots_[XUserMaxUserCount] = {};
  uint64_t chosen_xuids_[XUserMaxUserCount] = {};

  KinectCursor kinect_cursor_;
  uint8_t signed_in_user_ = XUserIndexAny;

  bool show_create_profile_ = true;
  bool creating_profile_ = false;
  char gamertag_[16] = "";
  bool valid_gamertag_ = false;
};

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif
