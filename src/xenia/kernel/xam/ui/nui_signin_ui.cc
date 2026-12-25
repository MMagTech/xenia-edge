/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// Kinect sign-in started by dcwestra (https://github.com/dcwestra/xenia-edge).

#include "xenia/kernel/xam/ui/nui_signin_ui.h"

#include <algorithm>

#include "third_party/fmt/include/fmt/format.h"
#include "xenia/kernel/xam/ui/nui_keyboard_ui.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

namespace {
// Two rows of three. The last tile closes the screen, and with more profiles
// than fit the one before it goes on to the next ones.
constexpr size_t kMaxTiles = 6;
}  // namespace

NuiSigninUI::NuiSigninUI(xe::ui::ImGuiDrawer* imgui_drawer,
                         xe::hid::InputSystem* input_system,
                         ProfileManager* profile_manager,
                         std::string back_label, uint8_t user_index)
    : NuiPanelUI(imgui_drawer, input_system, kWideSize),
      profile_manager_(profile_manager),
      back_label_(std::move(back_label)),
      user_index_(user_index) {
  LoadProfiles();
}

NuiSigninUI::~NuiSigninUI() {
  for (Profile& profile : profiles_) {
    ReleasePicture(std::move(profile.picture));
  }
}

void NuiSigninUI::LoadProfiles() {
  for (Profile& profile : profiles_) {
    ReleasePicture(std::move(profile.picture));
  }
  profiles_.clear();
  first_shown_ = 0;
  for (const auto& [xuid, account] : *profile_manager_->GetAccounts()) {
    Profile& profile = profiles_.emplace_back();
    profile.xuid = xuid;
    profile.gamertag = account.GetGamertagString();
    profile.signed_in = profile_manager_->GetUserIndexAssignedToProfile(xuid) <
                        XUserMaxUserCount;
    profile.picture = LoadPicture(profile_manager_->GetAccountIcon(xuid));
  }
}

std::string NuiSigninUI::GetLogResult() const {
  return signed_in_user_ == XUserIndexAny
             ? "nobody signed in"
             : fmt::format("signed in as user {}", signed_in_user_);
}

void NuiSigninUI::SignIn(uint64_t xuid) {
  uint8_t user_index = profile_manager_->GetUserIndexAssignedToProfile(xuid);
  if (user_index >= XUserMaxUserCount ||
      (user_index_ < XUserMaxUserCount && user_index != user_index_)) {
    profile_manager_->Login(xuid, user_index_);
    user_index = profile_manager_->GetUserIndexAssignedToProfile(xuid);
  }
  if (user_index < XUserMaxUserCount) {
    signed_in_user_ = user_index;
  }
  ClosePanel();
}

void NuiSigninUI::OnTile(int32_t id) {
  if (IsClosing()) {
    return;
  }
  if (id == kKeep) {
    const auto* profile = profile_manager_->GetProfile(uint8_t(0));
    if (profile) {
      SignIn(profile->xuid());
    } else {
      ClosePanel();
    }
  } else if (id == kBack) {
    ClosePanel();
  } else if (id == kCreate) {
    Cover(NuiKeyboardUI::ForNewProfile(imgui_drawer(), input_system_,
                                       profile_manager_, false));
  } else if (id == kMore) {
    first_shown_ += kMaxTiles - 2 - (CanCreate() ? 1 : 0);
    if (first_shown_ >= profiles_.size()) {
      first_shown_ = 0;
    }
    RestartHold();
  } else if (id >= kFirstProfile &&
             size_t(id - kFirstProfile) < profiles_.size()) {
    SignIn(profiles_[id - kFirstProfile].xuid);
  }
}

void NuiSigninUI::DrawPanel(ImGuiIO& io) {
  DrawTitle("Sign in");
  WriteText(kMargin, 28.0f, 28.0f, kTextColor, "Who is playing?");

  const Rect area = {kMargin, 96.0f, panel_size().x - 2.0f * kMargin, 380.0f};
  const bool can_create = CanCreate();
  if (profiles_.empty() && !can_create) {
    WriteTextWrapped(area.x, area.y, area.width, 22.0f, kQuietTextColor,
                     "There is no profile yet. Make one in the emulator's "
                     "Profile menu, with a controller or a keyboard.");
    DrawTile(kBack, {area.x, area.y + 190.0f, area.width, 190.0f},
             {.icon = Icon::kBack, .label = back_label_});
    DrawFooter("Hold your hand over a tile to choose it");
    return;
  }

  const size_t room = kMaxTiles - 1 - (can_create ? 1 : 0);
  const bool paged = profiles_.size() > room;
  const size_t shown_end =
      std::min(profiles_.size(), first_shown_ + (paged ? room - 1 : room));
  const size_t shown = shown_end - first_shown_;
  const size_t count = shown + (paged ? 1 : 0) + (can_create ? 1 : 0) + 1;
  const size_t top_count = count <= 3 ? count : (count + 1) / 2;
  const bool two_rows = count > top_count;
  const float row_height =
      two_rows ? (area.height - kTileGap) * 0.5f : area.height;
  for (size_t i = 0; i < count; ++i) {
    const bool top = i < top_count;
    const size_t row_count = top ? top_count : count - top_count;
    const size_t column = top ? i : i - top_count;
    const float width =
        (area.width - kTileGap * float(row_count - 1)) / float(row_count);
    const Rect rect = {area.x + float(column) * (width + kTileGap),
                       top ? area.y : area.y + row_height + kTileGap, width,
                       row_height};
    if (i < shown) {
      const Profile& profile = profiles_[first_shown_ + i];
      DrawTile(kFirstProfile + int32_t(first_shown_ + i), rect,
               {.label = profile.gamertag,
                .note = profile.signed_in ? "Signed in" : "",
                .is_player = true,
                .picture = profile.picture.get()});
    } else if (paged && i == shown) {
      DrawTile(kMore, rect, {.icon = Icon::kMore, .label = "More"});
    } else if (i + 1 < count) {
      DrawTile(kCreate, rect,
               {.icon = Icon::kPersonAdd, .label = "Create profile"});
    } else {
      DrawTile(kBack, rect, {.icon = Icon::kBack, .label = back_label_});
    }
    // A press may have closed the screen or turned the page.
    if (IsClosing() || first_shown_ + shown != shown_end) {
      break;
    }
  }
  DrawFooter("Hold your hand over your name to choose it");
}

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe
