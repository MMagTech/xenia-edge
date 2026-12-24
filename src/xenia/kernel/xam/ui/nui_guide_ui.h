/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_UI_NUI_GUIDE_UI_H_
#define XENIA_KERNEL_XAM_UI_NUI_GUIDE_UI_H_

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "xenia/kernel/xam/ui/nui_panel_ui.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

// The Kinect Guide and the question it asks before a title is left. It only
// draws and takes the choice.
class NuiGuideUI final : public NuiPanelUI {
 public:
  enum class Choice {
    kBack,
    kLeave,
    kAchievements,
    kSignIn,
    kTuner,
  };
  struct Tile {
    Choice choice;
    std::string label;
  };
  // Who is shown beside the tiles.
  struct Player {
    std::string gamertag;
    uint32_t gamerscore = 0;
    // PNG, may be empty.
    std::span<const uint8_t> picture;
  };

  // The first tile is the one selected at first, and the answer when the
  // dialog is closed without a choice. The Guide: wide, with the player.
  NuiGuideUI(xe::ui::ImGuiDrawer* imgui_drawer,
             xe::hid::InputSystem* input_system, std::string title,
             std::vector<Tile> tiles, const std::optional<Player>& player);
  // A question: smaller, with a line of text over the tiles.
  NuiGuideUI(xe::ui::ImGuiDrawer* imgui_drawer,
             xe::hid::InputSystem* input_system, std::string title,
             std::string text, std::vector<Tile> tiles);

  Choice choice() const { return tiles_[chosen_tile_].choice; }

 private:
  ~NuiGuideUI() override;

  void DrawPanel(ImGuiIO& io) override;
  void OnTile(int32_t id) override;
  void OnBack() override { OnTile(0); }

  std::string GetLogTitle() const override { return title_; }
  std::string GetLogText() const override;
  std::string GetLogResult() const override;

  void DrawTiles(const Rect& area);
  void DrawTileAt(size_t index, const Rect& rect);

  std::string title_;
  std::string text_;
  std::vector<Tile> tiles_;
  bool has_player_ = false;
  std::string gamertag_;
  uint32_t gamerscore_ = 0;
  std::unique_ptr<xe::ui::ImmediateTexture> picture_;
  size_t chosen_tile_ = 0;
};

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_UI_NUI_GUIDE_UI_H_
