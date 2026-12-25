/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/ui/nui_message_box_ui.h"

#include <algorithm>

#include "third_party/fmt/include/fmt/format.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

namespace {
constexpr float kTop = 28.0f;
constexpr float kMostHeight = 690.0f;
constexpr float kLineHeight = 1.36f;
// From the bottom of the tiles to the panel's, without and with help under
// them.
constexpr float kBottom = 34.0f;
constexpr float kBottomWithHelp = 62.0f;
}  // namespace

NuiMessageBoxUI::NuiMessageBoxUI(xe::ui::ImGuiDrawer* imgui_drawer,
                                 xe::hid::InputSystem* input_system,
                                 std::string title, std::string text,
                                 std::vector<std::string> buttons,
                                 uint32_t default_button)
    : NuiPanelUI(imgui_drawer, input_system, kSmallSize),
      title_(std::move(title)),
      text_(std::move(text)),
      buttons_(std::move(buttons)),
      default_button_(default_button < buttons_.size() ? default_button : 0),
      chosen_button_(default_button_) {
  if (title_.empty() && text_.empty()) {
    title_ = "Message";
  }
  SetFirstTile(int32_t(default_button_));
}

std::string NuiMessageBoxUI::GetLogText() const {
  std::string text = text_;
  for (size_t i = 0; i < buttons_.size(); ++i) {
    text += fmt::format("\n[{}] {}{}", i, buttons_[i],
                        i == default_button_ ? " (default)" : "");
  }
  return text;
}

std::string NuiMessageBoxUI::GetLogResult() const {
  return cancelled_ ? "cancelled"
                    : fmt::format("button [{}] {}", chosen_button_,
                                  chosen_button_ < buttons_.size()
                                      ? buttons_[chosen_button_]
                                      : "");
}

void NuiMessageBoxUI::Layout() {
  if (laid_out_scale_ == scale()) {
    return;
  }
  laid_out_scale_ = scale();

  // As the text needs: wider, then smaller.
  constexpr size_t kLinesInSmall = 8;
  constexpr size_t kLinesInWide = 12;
  ImVec2 size = kSmallSize;
  float width = size.x - 2.0f * kMargin;
  text_size_ = 22.0f;
  text_lines_ = WrapText(text_, width, text_size_);
  if (text_lines_.size() > kLinesInSmall) {
    size.x = kWideSize.x;
    width = size.x - 2.0f * kMargin;
    text_lines_ = WrapText(text_, width, text_size_);
    if (text_lines_.size() > kLinesInWide) {
      text_size_ = 18.0f;
      text_lines_ = WrapText(text_, width, text_size_);
    }
  }
  title_size_ = 32.0f;
  title_lines_ = WrapText(title_, width, title_size_);
  if (title_lines_.size() > 1) {
    title_size_ = 26.0f;
    title_lines_ = WrapText(title_, width, title_size_);
  }

  // Beside each other while the words can be read there, else one under the
  // other.
  const size_t count = buttons_.size();
  size_t columns = count;
  float tile_height = 130.0f;
  const float beside =
      (width - kTileGap * float(count - 1)) / float(std::max<size_t>(count, 1));
  const bool fits =
      count <= 3 && std::ranges::all_of(buttons_, [&](const auto& button) {
        return TextWidth(20.0f * scale(), button) <= (beside - 30.0f) * scale();
      });
  if (!fits) {
    columns = count > 5 ? 2 : 1;
    tile_height = 60.0f;
  }
  const size_t rows = (count + columns - 1) / columns;
  const float tiles_height =
      float(rows) * tile_height + float(rows - 1) * kTileGap;
  const float bottom = kinect_cursor().enabled() ? kBottomWithHelp : kBottom;

  text_top_ = kTop;
  if (!title_lines_.empty()) {
    text_top_ += float(title_lines_.size()) * title_size_ * kLineHeight + 8.0f;
  }
  const float line = text_size_ * kLineHeight;
  constexpr float kOverTiles = 34.0f;
  const float room =
      kMostHeight - text_top_ - kOverTiles - tiles_height - bottom;
  const size_t most_lines = size_t(std::max(room / line, 1.0f));
  if (text_lines_.size() > most_lines) {
    text_lines_.resize(most_lines);
    text_lines_.back() =
        Shortened(text_lines_.back() + "...", text_size_, width);
  }
  const float tiles_top =
      text_top_ + float(text_lines_.size()) * line + kOverTiles;
  size.y = tiles_top + tiles_height + bottom;
  SetPanelSize(size);

  tiles_.clear();
  const float tile_width =
      (width - kTileGap * float(columns - 1)) / float(columns);
  for (size_t i = 0; i < count; ++i) {
    tiles_.push_back({kMargin + float(i % columns) * (tile_width + kTileGap),
                      tiles_top + float(i / columns) * (tile_height + kTileGap),
                      tile_width, tile_height});
  }
}

void NuiMessageBoxUI::DrawPanel(ImGuiIO& io) {
  float y = kTop;
  for (const std::string& line : title_lines_) {
    WriteText(kMargin, y, title_size_, kTextColor, line);
    y += title_size_ * kLineHeight;
  }
  y = text_top_;
  for (const std::string& line : text_lines_) {
    WriteText(kMargin, y, text_size_, kQuietTextColor, line);
    y += text_size_ * kLineHeight;
  }
  for (size_t i = 0; i < tiles_.size(); ++i) {
    DrawTile(int32_t(i), tiles_[i], {.label = buttons_[i]});
  }
  DrawSmallHelp("Hold your hand over a button to choose it");
}

void NuiMessageBoxUI::OnTile(int32_t id) {
  if (IsClosing() || id < 0 || size_t(id) >= buttons_.size()) {
    return;
  }
  chosen_button_ = uint32_t(id);
  ClosePanel();
}

void NuiMessageBoxUI::OnBack() {
  cancelled_ = true;
  ClosePanel();
}

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe
