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

#include "xenia/kernel/xam/xam_ui.h"
#include "xenia/ui/immediate_drawer.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

// The Kinect Guide and the question it asks before a title is left: tiles on a
// panel over the title, chosen by holding a hand over one, with a controller
// or with the mouse. It only draws and takes the choice.
class NuiGuideUI final : public XamGamepadDialog {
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

  // See KinectCursor::Enable.
  void EnableKinectCursor(uint32_t tracking_id, bool fresh_hover_only = false) {
    kinect_cursor_.Enable(tracking_id, fresh_hover_only);
  }
  // Closes on the next draw with the first tile's answer. UI thread.
  void RequestClose() { close_requested_ = true; }

  Choice choice() const { return tiles_[chosen_tile_].choice; }

 private:
  ~NuiGuideUI() override;

  void OnDraw(ImGuiIO& io) override;

  std::string GetLogTitle() const override { return title_; }
  std::string GetLogText() const override;
  std::string GetLogResult() const override;

  void Choose(size_t tile);
  void DrawPlayer(ImVec2 origin, float scale) const;
  void DrawTiles(ImVec2 position, ImVec2 size, float scale);
  // Draws one tile and takes a press on it.
  void DrawTile(size_t index, ImVec2 position, ImVec2 size, float scale);

  std::string title_;
  std::string text_;
  std::vector<Tile> tiles_;
  bool has_player_ = false;
  std::string gamertag_;
  uint32_t gamerscore_ = 0;
  std::unique_ptr<xe::ui::ImmediateTexture> picture_;

  std::string popup_id_;
  bool has_opened_ = false;
  bool close_requested_ = false;
  KinectCursor kinect_cursor_;
  // Drawn as selected.
  size_t selected_tile_ = 0;
  // Of this frame: under the mouse, and with the focus; -1 for none.
  int32_t pointed_tile_ = -1;
  int32_t focused_tile_ = -1;
  size_t chosen_tile_ = 0;
};

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_UI_NUI_GUIDE_UI_H_
