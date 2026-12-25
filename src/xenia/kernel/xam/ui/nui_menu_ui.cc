/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/ui/nui_menu_ui.h"

#include <utility>

#include "xenia/hid/input_system.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

NuiMenuUI::NuiMenuUI(xe::ui::ImGuiDrawer* imgui_drawer,
                     xe::hid::InputSystem* input_system,
                     std::vector<Item> items, std::vector<Item> more_items,
                     const std::optional<Player>& player)
    : NuiPanelUI(imgui_drawer, input_system, kWideSize),
      pages_{std::move(items), std::move(more_items)} {
  if (player) {
    has_player_ = true;
    gamertag_ = player->gamertag;
    gamerscore_ = player->gamerscore;
    picture_ = LoadPicture(player->picture);
  }
}

NuiMenuUI::~NuiMenuUI() { ReleasePicture(std::move(picture_)); }

void NuiMenuUI::StartAt(std::string_view label) {
  for (int32_t page = 0; page < 2; ++page) {
    for (size_t i = 0; i < pages_[page].size(); ++i) {
      if (pages_[page][i].label == label) {
        page_ = page;
        SetFirstTile(page * kPageIds + int32_t(i));
        return;
      }
    }
  }
}

void NuiMenuUI::OnBack() {
  if (!page_) {
    ClosePanel();
    return;
  }
  page_ = 0;
  StartFromTile(kSwitchPage);
}

void NuiMenuUI::OnTile(int32_t id) {
  if (IsClosing()) {
    return;
  }
  const int32_t index = id - page_ * kPageIds;
  if (index == kSwitchPage) {
    if (page_) {
      OnBack();
    } else {
      page_ = 1;
      StartFromTile(kPageIds);
    }
    return;
  }
  if (index < 0 || size_t(index) >= pages_[page_].size()) {
    return;
  }
  const Item& item = pages_[page_][size_t(index)];
  if (item.is_on) {
    item.action();
    return;
  }
  chosen_ = item.label;
  action_ = item.action;
  ClosePanel();
}

bool NuiMenuUI::IsGuidePressed() {
  bool pressed = false;
  for (uint32_t i = 0; input_system_ && i < XUserMaxUserCount; ++i) {
    hid::X_INPUT_STATE state;
    const bool held =
        input_system_->GetStateForUI(i, 1, &state) == X_ERROR_SUCCESS &&
        (state.gamepad.buttons & hid::X_INPUT_GAMEPAD_GUIDE);
    pressed |= held && !guide_held_[i];
    guide_held_[i] = held;
  }
  return pressed;
}

void NuiMenuUI::DrawPanel(ImGuiIO& io) {
  // Nobody else hears it while a dialog is open.
  if (IsGuidePressed()) {
    CloseMenu();
  }
  const int32_t page = page_;
  DrawTitle(page ? "More" : "Guide");
  float left = kMargin;
  if (!page && has_player_) {
    DrawPlayer(picture_.get(), gamertag_, gamerscore_);
    left = kPlayerWidth;
  }
  const Rect area = {left, 96.0f, panel_size().x - left - kMargin, 380.0f};

  // Up to three rows, as full as each other, the first ones by one more.
  const std::vector<Item>& items = pages_[page];
  const size_t count = items.size() + 1;
  const size_t columns = count > 9 ? 4 : 3;
  const size_t rows = (count + columns - 1) / columns;
  const float height = (area.height - kTileGap * float(rows - 1)) / float(rows);
  size_t index = 0;
  for (size_t row = 0; row < rows; ++row) {
    const size_t in_row = count / rows + (row < count % rows ? 1 : 0);
    const float width =
        (area.width - kTileGap * float(in_row - 1)) / float(in_row);
    for (size_t i = 0; i < in_row; ++i, ++index) {
      const Rect rect = {area.x + float(i) * (width + kTileGap),
                         area.y + float(row) * (height + kTileGap), width,
                         height};
      const int32_t first_id = page * kPageIds;
      if (index == items.size()) {
        DrawTile(first_id + kSwitchPage, rect,
                 {.icon = page ? Icon::kBack : Icon::kMore,
                  .label = page ? "Back" : "More"});
        continue;
      }
      const Item& item = items[index];
      DrawTile(
          first_id + int32_t(index), rect,
          {.icon = item.icon,
           .label = item.label,
           .state = item.is_on ? (item.is_on() ? "On" : "Off") : item.state});
    }
  }
  DrawFooter({});
}

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe
