/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/ui/nui_notice_ui.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "xenia/kernel/xam/ui/nui_panel_ui.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

namespace {

using Icon = NuiPanelUI::Icon;
using Kind = xe::ui::NotificationContent::Kind;

struct Notice {
  Icon icon;
  std::string title;
  // Smaller, under the title.
  std::string note;
};

Notice GetNotice(const xe::ui::NotificationContent& content) {
  Notice notice = {Icon::kMessage, std::string(content.title),
                   std::string(content.description)};
  switch (content.kind) {
    case Kind::kAchievement:
      notice.icon = Icon::kTrophy;
      break;
    case Kind::kGuest:
      // The title's words are all in the description, on up to two lines.
      notice.title = std::move(notice.note);
      notice.note.clear();
      if (const size_t end = notice.title.find('\n');
          end != std::string::npos) {
        notice.note = notice.title.substr(end + 1);
        notice.title.resize(end);
      }
      break;
    case Kind::kHost:
      // The emulator's, by the titles it gives them. One that isn't here is
      // shown as it is, with the icon for a message.
      if (content.title == "Screenshot Created!") {
        notice = {Icon::kCamera, "Screenshot saved", ""};
      } else if (content.title == "Controller Vibration") {
        notice = {Icon::kController,
                  content.description.ends_with("On") ? "Vibration is on"
                                                      : "Vibration is off",
                  ""};
      } else if (content.title == "Title Update") {
        notice.icon = Icon::kDownload;
      } else if (content.title == "Warning!" || content.title == "Can't join") {
        notice.icon = Icon::kInfo;
      }
      break;
  }
  for (std::string* line : {&notice.title, &notice.note}) {
    std::ranges::replace(*line, '\n', ' ');
    std::erase(*line, '\r');
  }
  return notice;
}

}  // namespace

bool DrawNuiNotice(ImGuiIO& io, const xe::ui::NotificationContent& content) {
  if (!NuiPanelUI::IsUsed()) {
    return false;
  }
  constexpr float kHeight = 92.0f;
  constexpr float kInset = 12.0f;
  constexpr float kTile = kHeight - 2.0f * kInset;
  constexpr float kTextX = kInset + kTile + 18.0f;
  constexpr float kTitleSize = 26.0f;
  constexpr float kNoteSize = 21.0f;
  constexpr float kCornerMargin = 36.0f;
  constexpr float kWidest = 1100.0f;

  const ImVec2 layout = default_drawing_resolution;
  const float scale =
      std::min(io.DisplaySize.x / layout.x, io.DisplaySize.y / layout.y);
  const Notice notice = GetNotice(content);
  ImFont* font = ImGui::GetFont();
  auto text_width = [&](float size, const std::string& text) {
    return font->CalcTextSizeA(size * scale, FLT_MAX, 0.0f, text.c_str()).x;
  };
  const ImVec2 full(
      std::round(std::min(kTextX * scale +
                              std::max(text_width(kTitleSize, notice.title),
                                       text_width(kNoteSize, notice.note)) +
                              28.0f * scale,
                          kWidest * scale)),
      std::round(kHeight * scale));

  ImVec2 min;
  if (content.kind == Kind::kHost) {
    // The emulator's keep out of a title's way, in the top right corner.
    min = ImVec2(io.DisplaySize.x - kCornerMargin * scale - full.x,
                 kCornerMargin * scale);
  } else {
    // Where the title wants its notifications, around the middle of where the
    // other look puts its own, which is lower.
    const auto& places = notification_position_id_screen_offset;
    const ImVec2 place = content.position_id < places.size()
                             ? places[content.position_id]
                             : ImVec2(NAN, NAN);
    if (std::isnan(place.x)) {
      return true;
    }
    min.x = io.DisplaySize.x * place.x - (place.x < 0.3f   ? 0.0f
                                          : place.x > 0.7f ? full.x
                                                           : full.x * 0.5f);
    min.y = io.DisplaySize.y * place.y - 16.0f * scale;
  }
  min = ImVec2(std::round(min.x), std::round(min.y));
  const ImVec2 max(min.x + std::round(full.x * content.opened), min.y + full.y);

  ImDrawList* draw_list = ImGui::GetForegroundDrawList();
  NuiPanelUI::DrawPanelBack(draw_list, min, max, 1.5f * scale, 6.0f * scale);
  draw_list->PushClipRect(min, max, true);
  const ImVec2 tile_min(min.x + kInset * scale, min.y + kInset * scale);
  const ImVec2 tile_max(tile_min.x + kTile * scale, tile_min.y + kTile * scale);
  const ImU32 top = IM_COL32(0x77, 0xB8, 0x2E, 255);
  const ImU32 bottom = IM_COL32(0x54, 0x90, 0x18, 255);
  draw_list->AddRectFilledMultiColor(tile_min, tile_max, top, top, bottom,
                                     bottom);
  NuiPanelUI::DrawIcon(draw_list, notice.icon,
                       ImVec2((tile_min.x + tile_max.x) * 0.5f,
                              (tile_min.y + tile_max.y) * 0.5f),
                       44.0f * scale, IM_COL32_WHITE);
  auto write = [&](float y, float size, ImU32 color, const std::string& text) {
    draw_list->AddText(font, size * scale,
                       ImVec2(min.x + kTextX * scale, min.y + y * scale), color,
                       text.c_str());
  };
  if (notice.note.empty()) {
    write((kHeight - kTitleSize) * 0.5f, kTitleSize, NuiPanelUI::kTextColor,
          notice.title);
  } else {
    write(18.0f, kTitleSize, NuiPanelUI::kTextColor, notice.title);
    write(51.0f, kNoteSize, NuiPanelUI::kQuietTextColor, notice.note);
  }
  draw_list->PopClipRect();
  return true;
}

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe
