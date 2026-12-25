/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/ui/nui_disc_ui.h"

#include <algorithm>

#include "third_party/fmt/include/fmt/format.h"
#include "xenia/base/string_util.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

namespace {
constexpr float kTextTop = 80.0f;
constexpr float kTextSize = 22.0f;
constexpr float kLineHeight = 28.0f;
constexpr float kDiscHeight = 150.0f;
constexpr float kLowerHeight = 60.0f;
constexpr size_t kDiscsInRow = 4;
}  // namespace

NuiDiscUI::NuiDiscUI(xe::ui::ImGuiDrawer* imgui_drawer,
                     xe::hid::InputSystem* input_system,
                     const std::string& message,
                     std::vector<DiscSwapUI::DiscInfo> discs,
                     uint32_t disc_number)
    : NuiPanelUI(imgui_drawer, input_system, kSmallSize),
      disc_number_(disc_number),
      discs_(std::move(discs)) {
  constexpr std::string_view kError = "ERROR:";
  const size_t error = message.find(kError);
  text_ = xe::string_util::trim(message.substr(0, error));
  if (error != std::string::npos) {
    error_ = xe::string_util::trim(message.substr(error + kError.size()));
  }
  if (disc_number_ && disc_number_ <= discs_.size()) {
    SetFirstTile(kFirstDisc + int32_t(disc_number_) - 1);
  }
}

void NuiDiscUI::Layout() {
  const float width = kSmallSize.x - 2.0f * kMargin;
  // What was wrong is newer than what the title asked for.
  lines_ = WrapText(!error_.empty()  ? error_
                    : !text_.empty() ? text_
                                     : fmt::format("This game has {} discs. "
                                                   "Pick the one it asks for.",
                                                   discs_.size()),
                    width, kTextSize);
  if (lines_.size() > 5) {
    lines_.resize(5);
    lines_.back() += "...";
  }
  const size_t rows = (discs_.size() + kDiscsInRow - 1) / kDiscsInRow;
  SetPanelSize(
      ImVec2(kSmallSize.x, kTextTop + float(lines_.size()) * kLineHeight +
                               14.0f + float(rows) * (kDiscHeight + kTileGap) +
                               kLowerHeight + 72.0f));
}

void NuiDiscUI::OnTile(int32_t id) {
  if (IsClosing()) {
    return;
  }
  if (id == kBrowse) {
    result_ = DiscSwapResult::kBrowse;
  } else if (id >= kFirstDisc) {
    result_ = DiscSwapResult::kSelected;
    selected_path_ = discs_[size_t(id - kFirstDisc)].path;
  }
  ClosePanel();
}

void NuiDiscUI::DrawPanel(ImGuiIO& io) {
  WriteText(kMargin, 28.0f, 32.0f, kTextColor,
            disc_number_ ? fmt::format("Put in disc {}", disc_number_)
                         : "Change the disc");
  float y = kTextTop;
  for (const std::string& line : lines_) {
    WriteText(kMargin, y, kTextSize, kQuietTextColor, line);
    y += kLineHeight;
  }
  y += 14.0f;
  const float area_width = panel_size().x - 2.0f * kMargin;
  for (size_t first = 0; first < discs_.size(); first += kDiscsInRow) {
    const size_t count = std::min(discs_.size() - first, kDiscsInRow);
    const float width =
        (area_width - kTileGap * float(count - 1)) / float(count);
    for (size_t i = 0; i < count; ++i) {
      const auto& disc = discs_[first + i];
      DrawTile(
          kFirstDisc + int32_t(first + i),
          {kMargin + float(i) * (width + kTileGap), y, width, kDiscHeight},
          {.icon = Icon::kDisc,
           .label = disc.label.empty() ? fmt::format("Disc {}", first + i + 1)
                                       : disc.label});
    }
    y += kDiscHeight + kTileGap;
  }
  const float half = (area_width - kTileGap) * 0.5f;
  DrawTile(kBrowse, {kMargin, y, half, kLowerHeight},
           {.label = "Look for a file"});
  DrawTile(kCancel, {kMargin + half + kTileGap, y, half, kLowerHeight},
           {.label = "Cancel"});
  DrawButtonHelp(panel_size().y - 48.0f, {{"A", "Choose"}, {"B", "Back"}});
}

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe
