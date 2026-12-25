/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/ui/nui_achievements_ui.h"

#include <algorithm>
#include <cmath>

#include "third_party/fmt/include/fmt/format.h"
#include "xenia/base/string_util.h"
#include "xenia/hid/input_system.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/xam/xam_state.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

namespace {
constexpr float kTop = 96.0f;
constexpr float kHeight = 380.0f;
constexpr float kSideWidth = 156.0f;
constexpr float kRowHeight = 92.0f;
// The list's speed under a hand, in layout units a second.
constexpr float kHandSpeed = 260.0f;
constexpr float kStickSpeed = 900.0f;
}  // namespace

NuiAchievementsUI::NuiAchievementsUI(xe::ui::ImGuiDrawer* imgui_drawer,
                                     xe::hid::InputSystem* input_system,
                                     const TitleInfo& title_info,
                                     const UserProfile* profile)
    : NuiPanelUI(imgui_drawer, input_system, kWideSize) {
  title_name_ = xe::to_utf8(title_info.title_name);
  std::erase(title_name_, '\0');

  const auto* manager = kernel_state()->xam_state()->achievement_manager();
  achievements_ = manager->GetTitleAchievements(profile->xuid(), title_info.id);
  std::ranges::stable_partition(achievements_, [](const Achievement& entry) {
    return entry.IsUnlocked();
  });

  uint32_t unlocked = 0;
  uint32_t earned = 0;
  uint32_t total = 0;
  for (const Achievement& entry : achievements_) {
    total += entry.gamerscore;
    if (entry.IsUnlocked()) {
      ++unlocked;
      earned += entry.gamerscore;
    }
    if (!icons_.contains(entry.image_id)) {
      icons_[entry.image_id] = LoadPicture(manager->GetAchievementIcon(
          profile->xuid(), title_info.id, entry.achievement_id));
    }
  }
  summary_ = fmt::format("{} of {} unlocked, {} of {} G", unlocked,
                         achievements_.size(), WithSeparators(earned),
                         WithSeparators(total));
}

NuiAchievementsUI::~NuiAchievementsUI() {
  for (auto& [id, icon] : icons_) {
    ReleasePicture(std::move(icon));
  }
}

void NuiAchievementsUI::OnTile(int32_t id) {
  switch (id) {
    case kBack:
      ClosePanel();
      break;
    case kShowLocked:
      show_locked_ = !show_locked_;
      RestartHold();
      break;
    case kUp:
    case kDown:
      // A hand has been moving the list all the while it was held there.
      if (kinect_cursor().hovered() != id) {
        scroll_target_ += (id == kUp ? -3.0f : 3.0f) * kRowHeight;
      }
      break;
  }
}

void NuiAchievementsUI::Scroll(ImGuiIO& io, float view_height) {
  const float seconds = std::min(io.DeltaTime, 0.1f);
  if (kinect_cursor().hovered() == kUp) {
    scroll_target_ -= kHandSpeed * seconds;
  } else if (kinect_cursor().hovered() == kDown) {
    scroll_target_ += kHandSpeed * seconds;
  }
  scroll_target_ -= io.MouseWheel * kRowHeight;
  if (input_system_) {
    for (uint32_t i = 0; i < XUserMaxUserCount; ++i) {
      hid::X_INPUT_STATE state;
      if (input_system_->GetStateForUI(i, 1, &state)) {
        continue;
      }
      const int32_t stick = int16_t(state.gamepad.thumb_ry);
      if (std::abs(stick) > hid::X_INPUT_GAMEPAD_RIGHT_THUMB_DEADZONE) {
        scroll_target_ -= float(stick) / 32768.0f * kStickSpeed * seconds;
      }
      break;
    }
  }
  const float list_height = float(achievements_.size()) * kRowHeight;
  scroll_target_ = std::clamp(scroll_target_, 0.0f,
                              std::max(list_height - view_height, 0.0f));
  // Eased, so that it starts and stops softly.
  scroll_ += (scroll_target_ - scroll_) * (1.0f - std::exp(-seconds / 0.08f));
}

void NuiAchievementsUI::DrawPanel(ImGuiIO& io) {
  DrawTitle("Achievements");
  WriteText(kMargin, 24.0f, 24.0f, kTextColor, title_name_);
  WriteText(kMargin, 56.0f, 18.0f, kQuietTextColor, summary_);

  if (!kinect_cursor().enabled()) {
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, false) ||
        ImGui::IsKeyPressed(ImGuiKey_Y, false)) {
      show_locked_ = !show_locked_;
    }
    std::vector<ListRow> rows;
    for (const Achievement& entry : achievements_) {
      rows.push_back(GetRow(entry));
    }
    DrawList(io, {kMargin, kTop, panel_size().x - 2.0f * kMargin, kHeight},
             rows, kFirstRow);
    DrawFooter({}, {{"Y", show_locked_ ? "Hide locked" : "Show locked"},
                    {"B", "Back"}});
    return;
  }

  const float list_x = kMargin + kSideWidth + kTileGap;
  const float list_width = panel_size().x - 2.0f * list_x;
  Scroll(io, kHeight);
  DrawRect({list_x, kTop, list_width, kHeight}, IM_COL32(255, 255, 255, 115));
  ImDrawList* draw_list = ImGui::GetWindowDrawList();
  draw_list->PushClipRect(At(list_x, kTop),
                          At(list_x + list_width, kTop + kHeight), true);
  for (size_t i = 0; i < achievements_.size(); ++i) {
    const float y = kTop + float(i) * kRowHeight - scroll_;
    if (y + kRowHeight > kTop && y < kTop + kHeight) {
      DrawEntry(achievements_[i], list_x, y, list_width);
    }
  }
  draw_list->PopClipRect();
  const float list_height = float(achievements_.size()) * kRowHeight;
  if (list_height > kHeight) {
    constexpr float kTrack = kHeight - 12.0f;
    const float bar = std::max(kTrack * kHeight / list_height, 24.0f);
    const float down = scroll_ / (list_height - kHeight);
    DrawRect({list_x + list_width - 11.0f, kTop + 6.0f + (kTrack - bar) * down,
              6.0f, bar},
             IM_COL32(0x8A, 0x93, 0x99, 0xFF));
  }

  constexpr float kTileHeight = (kHeight - kTileGap) * 0.5f;
  constexpr float kLowerTop = kTop + kTileHeight + kTileGap;
  const float right_x = panel_size().x - kMargin - kSideWidth;
  DrawTile(kBack, {kMargin, kTop, kSideWidth, kTileHeight},
           {.icon = Icon::kBack, .label = "Back"});
  DrawTile(kShowLocked, {kMargin, kLowerTop, kSideWidth, kTileHeight},
           {.icon = Icon::kEye,
            .label = show_locked_ ? "Hide locked" : "Show locked"});
  DrawTile(kUp, {right_x, kTop, kSideWidth, kTileHeight},
           {.icon = Icon::kUp, .label = "Up"});
  DrawTile(kDown, {right_x, kLowerTop, kSideWidth, kTileHeight},
           {.icon = Icon::kDown, .label = "Down"});
  DrawFooter("Hold your hand over Up or Down to move the list");
}

NuiPanelUI::ListRow NuiAchievementsUI::GetRow(const Achievement& entry) const {
  const bool unlocked = entry.IsUnlocked();
  const bool shown = unlocked || show_locked_;
  const bool secret =
      !shown &&
      !(entry.flags & static_cast<uint32_t>(AchievementFlags::kShowUnachieved));
  ListRow row;
  row.label =
      secret ? "Secret achievement" : xe::to_utf8(entry.achievement_name);
  row.note = secret ? "Keep playing to find out."
                    : xe::to_utf8(shown ? entry.unlocked_description
                                        : entry.locked_description);
  std::erase(row.label, '\0');
  std::erase(row.note, '\0');
  row.state = fmt::format("{} G", entry.gamerscore);
  row.quiet = !unlocked;
  row.icon = Icon::kTrophy;
  if (shown) {
    const auto it = icons_.find(entry.image_id);
    row.picture = it != icons_.end() ? it->second.get() : nullptr;
  }
  if (!row.picture && !unlocked) {
    row.picture = imgui_drawer()->GetLockedAchievementIcon();
  }
  return row;
}

void NuiAchievementsUI::DrawEntry(const Achievement& entry, float x, float y,
                                  float width) {
  const ListRow row = GetRow(entry);
  constexpr float kIconSize = 64.0f;
  const float icon_x = x + 12.0f;
  const float icon_y = y + (kRowHeight - kIconSize) * 0.5f;
  if (row.picture) {
    ImGui::GetWindowDrawList()->AddImage(
        reinterpret_cast<ImTextureID>(row.picture), At(icon_x, icon_y),
        At(icon_x + kIconSize, icon_y + kIconSize), ImVec2(0.0f, 0.0f),
        ImVec2(1.0f, 1.0f),
        row.quiet ? IM_COL32(255, 255, 255, 150) : IM_COL32_WHITE);
  } else {
    DrawRect({icon_x, icon_y, kIconSize, kIconSize}, kGreen);
    DrawIcon(row.icon, icon_x + kIconSize * 0.5f, icon_y + kIconSize * 0.5f,
             38.0f, IM_COL32_WHITE);
  }

  const ImU32 color = row.quiet ? IM_COL32(0x62, 0x6B, 0x71, 0xFF) : kTextColor;
  const float text_x = icon_x + kIconSize + 16.0f;
  constexpr float kPointsWidth = 96.0f;
  WriteTextWrapped(text_x, y + 11.0f, x + width - kPointsWidth - text_x, 22.0f,
                   color, row.label, 1);
  WriteTextWrapped(text_x, y + 40.0f, x + width - kPointsWidth - text_x, 17.0f,
                   kQuietTextColor, row.note, 2);
  WriteTextRight(x + width - 26.0f, y + 33.0f, 22.0f, color, row.state);
  DrawRect({x, y + kRowHeight - 1.0f, width, 1.0f}, IM_COL32(60, 70, 76, 56));
}

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe
