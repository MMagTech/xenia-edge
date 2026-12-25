/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/ui/nui_profiles_ui.h"

#include <algorithm>

#include "third_party/fmt/include/fmt/format.h"
#include "xenia/kernel/xam/ui/nui_keyboard_ui.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

namespace {
// In the upper row, "Create profile" among them.
constexpr size_t kUpperTiles = 4;
constexpr float kUpperHeight = 250.0f;
}  // namespace

NuiProfilesUI::NuiProfilesUI(xe::ui::ImGuiDrawer* imgui_drawer,
                             xe::hid::InputSystem* input_system,
                             ProfileManager* profile_manager)
    : NuiPanelUI(imgui_drawer, input_system, kWideSize),
      profile_manager_(profile_manager) {
  LoadProfiles();
}

NuiProfilesUI::~NuiProfilesUI() {
  for (Profile& profile : profiles_) {
    ReleasePicture(std::move(profile.picture));
  }
}

void NuiProfilesUI::LoadProfiles() {
  for (Profile& profile : profiles_) {
    ReleasePicture(std::move(profile.picture));
  }
  profiles_.clear();
  for (const auto& [xuid, account] : *profile_manager_->GetAccounts()) {
    Profile& profile = profiles_.emplace_back();
    profile.xuid = xuid;
    profile.gamertag = account.GetGamertagString();
    profile.user_index = profile_manager_->GetUserIndexAssignedToProfile(xuid);
    profile.live = account.IsLiveEnabled();
    profile.picture = LoadPicture(profile_manager_->GetAccountIcon(xuid));
  }
}

const NuiProfilesUI::Profile* NuiProfilesUI::GetSignedIn(
    uint8_t user_index) const {
  const auto it =
      std::ranges::find(profiles_, user_index, &Profile::user_index);
  return it != profiles_.end() ? &*it : nullptr;
}

const NuiProfilesUI::Profile* NuiProfilesUI::GetToSignOut() const {
  if (last_selected_ < profiles_.size() &&
      profiles_[last_selected_].user_index < XUserMaxUserCount) {
    return &profiles_[last_selected_];
  }
  const auto it = std::ranges::find_if(profiles_, [](const Profile& profile) {
    return profile.user_index < XUserMaxUserCount;
  });
  return it != profiles_.end() ? &*it : nullptr;
}

void NuiProfilesUI::ChooseProfile(size_t index) {
  const Profile& profile = profiles_[index];
  if (profile.user_index >= XUserMaxUserCount) {
    uint8_t place = uint8_t(PressingController());
    if (place >= XUserMaxUserCount) {
      // By the mouse or a keyboard: the first free one.
      place = 0;
      while (place < XUserMaxUserCount && GetSignedIn(place)) {
        ++place;
      }
    }
    if (place < XUserMaxUserCount && !GetSignedIn(place)) {
      profile_manager_->Login(profile.xuid, place);
      LoadProfiles();
      return;
    }
  }
  asks_controller_ = true;
  asked_for_ = index;
  // Not one whose player a second press in a hurry would sign out.
  int32_t first = kBack;
  for (uint8_t i = 0; i < XUserMaxUserCount && first == kBack; ++i) {
    if (i == profile.user_index ||
        (profile.user_index >= XUserMaxUserCount && !GetSignedIn(i))) {
      first = kFirstController + i;
    }
  }
  StartFromTile(first);
}

void NuiProfilesUI::OnBack() {
  if (!asks_controller_) {
    ClosePanel();
    return;
  }
  asks_controller_ = false;
  StartFromTile(kFirstProfile + int32_t(asked_for_));
}

void NuiProfilesUI::OnTile(int32_t id) {
  if (IsClosing()) {
    return;
  }
  if (id == kBack) {
    OnBack();
  } else if (id == kSignOut) {
    if (const Profile* profile = GetToSignOut()) {
      profile_manager_->Logout(profile->user_index);
      LoadProfiles();
    }
  } else if (id == kMore) {
    first_shown_ += kUpperTiles;
    if (first_shown_ > profiles_.size()) {
      first_shown_ = 0;
    }
  } else if (id == kCreate) {
    Cover(NuiKeyboardUI::ForNewProfile(imgui_drawer(), input_system_,
                                       profile_manager_, true));
  } else if (id == kLive) {
    const Profile& profile = profiles_[asked_for_];
    if (const auto* account = profile_manager_->GetAccount(profile.xuid)) {
      X_XAMACCOUNTINFO changed = *account;
      changed.ToggleLiveFlag(!profile.live);
      profile_manager_->UpdateAccount(profile.xuid, &changed);
      LoadProfiles();
    }
  } else if (id >= kFirstProfile) {
    if (size_t(id - kFirstProfile) < profiles_.size()) {
      ChooseProfile(size_t(id - kFirstProfile));
    }
  } else if (id >= kFirstController) {
    profile_manager_->Login(profiles_[asked_for_].xuid,
                            uint8_t(id - kFirstController));
    LoadProfiles();
    OnBack();
  }
}

NuiPanelUI::Rect NuiProfilesUI::LowerTile(const Rect& area, size_t index,
                                          size_t count) const {
  const float width = (area.width - kTileGap * float(count - 1)) / float(count);
  return {area.x + float(index) * (width + kTileGap),
          area.y + kUpperHeight + kTileGap, width,
          area.height - kUpperHeight - kTileGap};
}

void NuiProfilesUI::DrawPanel(ImGuiIO& io) {
  const Rect area = {kMargin, 96.0f, panel_size().x - 2.0f * kMargin, 380.0f};
  DrawTitle("Profiles");
  if (asks_controller_) {
    DrawControllers(area);
  } else {
    DrawProfiles(area);
  }
  DrawFooter({});
}

void NuiProfilesUI::DrawProfiles(const Rect& area) {
  if (profiles_.empty()) {
    WriteText(kMargin, 32.0f, 24.0f, kTextColor, "There is no profile yet");
  }
  const size_t first_shown = first_shown_;
  const size_t items = profiles_.size() + 1;
  const float width =
      (area.width - kTileGap * float(kUpperTiles - 1)) / float(kUpperTiles);
  for (size_t i = first_shown; i < std::min(first_shown + kUpperTiles, items);
       ++i) {
    const Rect rect = {area.x + float(i - first_shown) * (width + kTileGap),
                       area.y, width, kUpperHeight};
    if (i == profiles_.size()) {
      DrawTile(kCreate, rect,
               {.icon = Icon::kPersonAdd, .label = "Create profile"});
      break;
    }
    const Profile& profile = profiles_[i];
    const int32_t id = kFirstProfile + int32_t(i);
    if (IsSelected(id)) {
      last_selected_ = i;
    }
    DrawTile(id, rect,
             {.label = profile.gamertag,
              .note = profile.user_index < XUserMaxUserCount
                          ? fmt::format("Signed in, controller {}",
                                        profile.user_index + 1)
                          : "",
              .is_player = true,
              .picture = profile.picture.get()});
    if (asks_controller_ || i >= profiles_.size()) {
      // The press went on to another page.
      return;
    }
  }

  const Profile* signed_in = GetToSignOut();
  const bool paged = items > kUpperTiles;
  const size_t count = 1 + (signed_in ? 1 : 0) + (paged ? 1 : 0);
  size_t index = 0;
  if (signed_in) {
    DrawTile(kSignOut, LowerTile(area, index++, count),
             {.label = "Sign out " + signed_in->gamertag});
  }
  if (paged) {
    DrawTile(kMore, LowerTile(area, index++, count), {.label = "More"});
  }
  DrawTile(kBack, LowerTile(area, index, count), {.label = "Back"});
}

void NuiProfilesUI::DrawControllers(const Rect& area) {
  const Profile& profile = profiles_[asked_for_];
  const bool signed_in = profile.user_index < XUserMaxUserCount;
  WriteText(
      kMargin, 32.0f, 24.0f, kTextColor,
      fmt::format("Which controller is {} playing with?", profile.gamertag));
  const float width = (area.width - kTileGap * float(XUserMaxUserCount - 1)) /
                      float(XUserMaxUserCount);
  for (uint8_t i = 0; i < XUserMaxUserCount; ++i) {
    const Profile* there = GetSignedIn(i);
    DrawTile(
        kFirstController + i,
        {area.x + float(i) * (width + kTileGap), area.y, width, kUpperHeight},
        {.icon = Icon::kController,
         .label = fmt::format("Controller {}", i + 1),
         .note = !there              ? "Free"
                 : there == &profile ? "This one now"
                                     : there->gamertag + " signs out"});
    if (!asks_controller_) {
      return;
    }
  }
  if (signed_in) {
    DrawTile(kLive, LowerTile(area, 0, 2),
             {.label = "Xbox Live", .state = profile.live ? "On" : "Off"});
  }
  DrawTile(kBack, LowerTile(area, signed_in ? 1 : 0, signed_in ? 2 : 1),
           {.label = "Back"});
}

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe
