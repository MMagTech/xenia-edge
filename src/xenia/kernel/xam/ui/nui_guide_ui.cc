/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/ui/nui_guide_ui.h"

#include <algorithm>

#include "third_party/fmt/include/fmt/format.h"
#include "xenia/base/assert.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

NuiGuideUI::NuiGuideUI(xe::ui::ImGuiDrawer* imgui_drawer,
                       xe::hid::InputSystem* input_system, std::string title,
                       std::vector<Tile> tiles,
                       const std::optional<Player>& player)
    : NuiPanelUI(imgui_drawer, input_system, kWideSize),
      title_(std::move(title)),
      tiles_(std::move(tiles)) {
  assert_false(tiles_.empty());
  if (player) {
    has_player_ = true;
    gamertag_ = player->gamertag;
    gamerscore_ = player->gamerscore;
    picture_ = LoadPicture(player->picture);
  }
}

NuiGuideUI::NuiGuideUI(xe::ui::ImGuiDrawer* imgui_drawer,
                       xe::hid::InputSystem* input_system, std::string title,
                       std::string text, std::vector<Tile> tiles)
    : NuiPanelUI(imgui_drawer, input_system, kSmallSize),
      title_(std::move(title)),
      text_(std::move(text)),
      tiles_(std::move(tiles)) {
  assert_false(tiles_.empty());
}

NuiGuideUI::~NuiGuideUI() { ReleasePicture(std::move(picture_)); }

std::string NuiGuideUI::GetLogText() const {
  std::string text = text_;
  for (size_t i = 0; i < tiles_.size(); ++i) {
    text += fmt::format("\n[{}] {}{}", i, tiles_[i].label,
                        i == 0 ? " (default)" : "");
  }
  return text;
}

std::string NuiGuideUI::GetLogResult() const {
  return fmt::format("tile [{}] {}", chosen_tile_, tiles_[chosen_tile_].label);
}

void NuiGuideUI::OnTile(int32_t id) {
  if (IsClosing() || id < 0 || size_t(id) >= tiles_.size()) {
    return;
  }
  chosen_tile_ = size_t(id);
  ClosePanel();
}

void NuiGuideUI::DrawPanel(ImGuiIO& io) {
  if (!text_.empty()) {
    WriteText(kMargin, 28.0f, 32.0f, kTextColor, title_);
    WriteText(kMargin, 78.0f, 22.0f, kQuietTextColor, text_);
    if (kinect_cursor().enabled()) {
      DrawTiles({kMargin, 156.0f, panel_size().x - 2.0f * kMargin, 190.0f});
      DrawMoveHelp();
    } else {
      DrawTiles({kMargin, 132.0f, panel_size().x - 2.0f * kMargin, 176.0f});
      DrawButtonHelp(334.0f, {{"A", "Choose"}, {"B", "Back"}});
    }
    return;
  }
  DrawTitle(title_);
  float tiles_left = kMargin;
  if (has_player_) {
    DrawPlayer(picture_.get(), gamertag_, gamerscore_);
    tiles_left = kPlayerWidth;
  }
  DrawTiles({tiles_left, 96.0f, panel_size().x - tiles_left - kMargin, 380.0f});
  DrawFooter("Hold your hand over a tile to choose it");
}

void NuiGuideUI::DrawTiles(const Rect& area) {
  // One row of up to two, else the first two in the top row, the first one
  // twice as wide, and the rest filling the row under them.
  const size_t top_count = std::min<size_t>(tiles_.size(), 2);
  const size_t bottom_count = tiles_.size() - top_count;
  if (!bottom_count) {
    const float width =
        (area.width - kTileGap * float(top_count - 1)) / float(top_count);
    for (size_t i = 0; i < top_count; ++i) {
      DrawTileAt(i, {area.x + float(i) * (width + kTileGap), area.y, width,
                     area.height});
    }
    return;
  }
  const float row_height = (area.height - kTileGap) * 0.5f;
  const float third = (area.width - kTileGap * 2.0f) / 3.0f;
  const float first_width = third * 2.0f + kTileGap;
  DrawTileAt(0, {area.x, area.y, first_width, row_height});
  DrawTileAt(1, {area.x + first_width + kTileGap, area.y, third, row_height});
  const float width =
      (area.width - kTileGap * float(bottom_count - 1)) / float(bottom_count);
  for (size_t i = 0; i < bottom_count; ++i) {
    DrawTileAt(top_count + i,
               {area.x + float(i) * (width + kTileGap),
                area.y + row_height + kTileGap, width, row_height});
  }
}

void NuiGuideUI::DrawTileAt(size_t index, const Rect& rect) {
  const Tile& tile = tiles_[index];
  TileLook look;
  look.label = tile.label;
  switch (tile.choice) {
    case Choice::kBack:
      look.icon = Icon::kPlay;
      break;
    case Choice::kLeave:
      look.icon = Icon::kHome;
      break;
    case Choice::kAchievements:
      look.icon = Icon::kTrophy;
      break;
    case Choice::kSignIn:
      look.icon = Icon::kPerson;
      break;
    case Choice::kTuner:
      look.icon = Icon::kSliders;
      break;
    case Choice::kQuit:
      look.icon = Icon::kPower;
      break;
  }
  DrawTile(int32_t(index), rect, look);
}

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe
