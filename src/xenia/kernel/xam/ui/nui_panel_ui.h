/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_UI_NUI_PANEL_UI_H_
#define XENIA_KERNEL_XAM_UI_NUI_PANEL_UI_H_

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

#include "xenia/kernel/xam/xam_ui.h"
#include "xenia/ui/immediate_drawer.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

// What the Kinect Guide and the screens opened from it share: a panel over the
// title with tiles on it, chosen by holding a hand over one, with a controller
// or with the mouse. Laid out for a 1280x720 screen and scaled to the window,
// so it is as large on every screen as seen from where a Kinect player stands.
class NuiPanelUI : public XamGamepadDialog {
 public:
  enum class Icon {
    kNone,
    kPlay,
    kHome,
    kTrophy,
    kPerson,
    kSliders,
    kBack,
    kUp,
    kDown,
    kEye,
    kMore,
    kDownload,
    kClose,
    kRetry,
    kShirt,
    kController,
    kPencil,
  };

  void EnableKinectCursor(
      uint32_t tracking_id,
      KinectCursor::Start start = KinectCursor::Start::kAtOnce) {
    kinect_cursor_.Enable(tracking_id, start);
  }
  // Closes on the next draw, as going back would. UI thread.
  void RequestClose() { close_requested_ = true; }

 protected:
  // The Guide's size, and that of a question.
  static constexpr ImVec2 kWideSize = ImVec2(1020.0f, 564.0f);
  static constexpr ImVec2 kSmallSize = ImVec2(700.0f, 380.0f);
  static constexpr float kMargin = 36.0f;
  static constexpr float kTileGap = 14.0f;

  static constexpr ImU32 kTextColor = IM_COL32(0x2E, 0x34, 0x38, 0xFF);
  static constexpr ImU32 kQuietTextColor = IM_COL32(0x54, 0x5C, 0x62, 0xFF);
  static constexpr ImU32 kGreen = IM_COL32(0x5F, 0x9F, 0x20, 0xFF);

  struct Rect {
    float x, y, width, height;
  };
  struct TileLook {
    Icon icon = Icon::kNone;
    std::string label;
    // Smaller, under the label.
    std::string note;
    // The player's picture, or a stand-in for it, in place of the icon.
    bool is_player = false;
    // The player's, or one in place of the icon.
    xe::ui::ImmediateTexture* picture = nullptr;
  };

  NuiPanelUI(xe::ui::ImGuiDrawer* imgui_drawer,
             xe::hid::InputSystem* input_system, ImVec2 size);
  ~NuiPanelUI() override;

  void OnDraw(ImGuiIO& io) final;

  // Draws what is on the panel. Positions are in the layout's units from the
  // panel's top left corner.
  virtual void DrawPanel(ImGuiIO& io) = 0;
  // A tile was chosen.
  virtual void OnTile(int32_t id) = 0;
  // The same, by a hand held over it.
  virtual void OnHandTile(int32_t id) { OnTile(id); }
  // Escape, B, or RequestClose. Closes the panel unless overridden.
  virtual void OnBack() { ClosePanel(); }

  void ClosePanel();
  const KinectCursor& kinect_cursor() const { return kinect_cursor_; }
  // For a tile that stays, or another that takes its place under the hand.
  void RestartHold() { kinect_cursor_.RestartHold(); }
  // For something new to read, with a tile where the hand may be.
  void WaitForMove() { kinect_cursor_.WaitForMove(); }

  // Loads a PNG; null for none.
  std::unique_ptr<xe::ui::ImmediateTexture> LoadPicture(
      std::span<const uint8_t> png);
  // The frame a dialog closes in may still draw its pictures.
  void ReleasePicture(std::unique_ptr<xe::ui::ImmediateTexture> picture);

  ImVec2 At(float x, float y) const {
    return ImVec2(origin_.x + x * scale_, origin_.y + y * scale_);
  }
  float scale() const { return scale_; }
  ImVec2 panel_size() const { return size_; }

  void WriteText(float x, float y, float size, ImU32 color,
                 std::string_view text) const;
  void WriteTextRight(float right, float y, float size, ImU32 color,
                      std::string_view text) const;
  // Wraps at the width. Leaves out what doesn't fit in max_lines, if given.
  void WriteTextWrapped(float x, float y, float width, float size, ImU32 color,
                        std::string_view text, uint32_t max_lines = 0) const;
  static float TextWidth(float size, std::string_view text);
  void DrawRect(const Rect& rect, ImU32 color) const;
  void DrawIcon(Icon icon, float center_x, float center_y, float size,
                ImU32 color) const;
  // A picture on a white square with an edge, or a person without one.
  void DrawPlayerPicture(xe::ui::ImmediateTexture* picture, float x, float y,
                         float size) const;
  // The screen's name at the top right.
  void DrawTitle(std::string_view title) const;
  static std::string ClockText();
  // A line of help for a hand, and the clock.
  void DrawFooter(std::string_view hand_help) const;
  // For a small panel: only the help for a hand that has yet to move.
  void DrawMoveHelp() const;

  // Draws a tile and takes a press on it. The first tile a panel draws has a
  // controller's focus at first, and again when the one that had it is gone.
  void DrawTile(int32_t id, const Rect& rect, const TileLook& look);

  // The parts of a tile, for a panel with a look of its own.
  // Takes a press by a controller or the mouse. Returns whether there was one.
  bool PlaceItem(int32_t id, const Rect& rect, bool enabled = true);
  // Has a hand choose the tile while it is over the place.
  void TrackHand(int32_t id, const Rect& rect, bool careful = false);
  bool IsSelected(int32_t id) const { return selected_tile_ == id; }
  // lit: green without being selected, for something switched on.
  void DrawTileBack(const Rect& rect, bool selected, bool lit = false,
                    float opacity = 1.0f) const;
  // The one with a controller's focus at first, and again when the one that had
  // it is gone or disabled, in place of the first drawn.
  void SetFirstTile(int32_t id) {
    starting_tile_ = first_tile_ = selected_tile_ = id;
  }
  // The same for the next page of a panel that is open: a controller's focus
  // moves there too, which a hand leaves where it was.
  void StartFromTile(int32_t id) {
    SetFirstTile(id);
    start_requested_ = true;
  }

  // "1250" as "1,250".
  static std::string WithSeparators(uint32_t number);

 private:
  ImVec2 size_;
  float scale_ = 1.0f;
  ImVec2 origin_;

  std::string popup_id_;
  bool has_opened_ = false;
  bool close_requested_ = false;
  bool back_released_ = false;
  KinectCursor kinect_cursor_;
  // Drawn as selected, -1 for none.
  int32_t selected_tile_ = -1;
  // Whether this frame drew it as one to press, and whether the last one
  // didn't.
  bool selected_is_drawn_ = false;
  bool selected_is_gone_ = false;
  // Of this frame: under the mouse, and with the focus; -1 for none.
  int32_t pointed_tile_ = -1;
  int32_t focused_tile_ = -1;
  // The one set to be first, -1 for the first one drawn.
  int32_t starting_tile_ = -1;
  // Has the focus when the selection starts over, -1 before it is drawn.
  int32_t first_tile_ = -1;
  // The selection starts over in this frame.
  bool starts_over_ = false;
  // It is to start over from starting_tile_.
  bool start_requested_ = false;
};

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_UI_NUI_PANEL_UI_H_
