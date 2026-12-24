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
#include <chrono>
#include <cmath>
#include <ctime>

#include "third_party/fmt/include/fmt/chrono.h"
#include "third_party/fmt/include/fmt/format.h"
#include "xenia/base/assert.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

namespace {

// Everything is laid out for a 1280x720 screen and scaled to the window.
constexpr ImVec2 kLayoutSize(1280.0f, 720.0f);
constexpr ImVec2 kGuideSize(1020.0f, 564.0f);
constexpr ImVec2 kQuestionSize(700.0f, 380.0f);
constexpr float kMargin = 36.0f;
constexpr float kTileGap = 14.0f;
constexpr float kPi = 3.14159265f;

constexpr ImU32 kTextColor = IM_COL32(0x2E, 0x34, 0x38, 0xFF);
constexpr ImU32 kQuietTextColor = IM_COL32(0x54, 0x5C, 0x62, 0xFF);

void DrawText(ImDrawList* draw_list, ImVec2 position, float size, ImU32 color,
              const std::string& text) {
  draw_list->AddText(ImGui::GetFont(), size, position, color, text.c_str());
}

float TextWidth(float size, const std::string& text) {
  return ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x;
}

// "1250" as "1,250".
std::string WithSeparators(uint32_t number) {
  std::string text = std::to_string(number);
  for (int32_t i = int32_t(text.size()) - 3; i > 0; i -= 3) {
    text.insert(size_t(i), ",");
  }
  return text;
}

std::string ClockText() {
  const std::time_t now =
      std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  std::string text = fmt::format("{:%I:%M %p}", *std::localtime(&now));
  if (text.starts_with('0')) {
    text.erase(0, 1);
  }
  return text;
}

// Line drawings on a 24x24 grid.
class IconPen {
 public:
  IconPen(ImDrawList* draw_list, ImVec2 center, float size, ImU32 color)
      : draw_list_(draw_list),
        origin_(center.x - size * 0.5f, center.y - size * 0.5f),
        unit_(size / 24.0f),
        color_(color) {}

  IconPen& To(float x, float y) {
    draw_list_->PathLineTo(At(x, y));
    return *this;
  }
  IconPen& Arc(float x, float y, float radius, float from, float to) {
    draw_list_->PathArcTo(At(x, y), radius * unit_, from, to, 24);
    return *this;
  }
  void Stroke(bool closed = false) {
    draw_list_->PathStroke(color_, thickness(),
                           closed ? ImDrawFlags_Closed : ImDrawFlags_None);
  }
  void Line(float x0, float y0, float x1, float y1) {
    To(x0, y0).To(x1, y1).Stroke();
    Dot(x0, y0);
    Dot(x1, y1);
  }
  void Circle(float x, float y, float radius) {
    draw_list_->AddCircle(At(x, y), radius * unit_, color_, 32, thickness());
  }
  // Rounds the end of a line.
  void Dot(float x, float y) {
    draw_list_->AddCircleFilled(At(x, y), thickness() * 0.5f, color_, 12);
  }

 private:
  ImVec2 At(float x, float y) const {
    return ImVec2(origin_.x + x * unit_, origin_.y + y * unit_);
  }
  float thickness() const { return 2.0f * unit_; }

  ImDrawList* draw_list_;
  ImVec2 origin_;
  float unit_;
  ImU32 color_;
};

void DrawPerson(IconPen& pen, float x, float y) {
  pen.Circle(x, y - 5.0f, 3.8f);
  pen.To(x - 6.5f, y + 8.5f)
      .Arc(x, y + 6.0f, 6.5f, kPi, 2.0f * kPi)
      .To(x + 6.5f, y + 8.5f)
      .Stroke();
  pen.Dot(x - 6.5f, y + 8.5f);
  pen.Dot(x + 6.5f, y + 8.5f);
}

void DrawIcon(ImDrawList* draw_list, NuiGuideUI::Choice choice, ImVec2 center,
              float size, ImU32 color) {
  IconPen pen(draw_list, center, size, color);
  switch (choice) {
    case NuiGuideUI::Choice::kBack:
      pen.To(7.0f, 4.0f).To(20.0f, 12.0f).To(7.0f, 20.0f).Stroke(true);
      break;
    case NuiGuideUI::Choice::kLeave:
      pen.To(3.0f, 12.0f).To(12.0f, 3.5f).To(21.0f, 12.0f).Stroke();
      pen.Dot(3.0f, 12.0f);
      pen.Dot(21.0f, 12.0f);
      pen.To(5.5f, 10.0f)
          .To(5.5f, 20.5f)
          .To(18.5f, 20.5f)
          .To(18.5f, 10.0f)
          .Stroke();
      pen.To(9.5f, 20.5f)
          .To(9.5f, 14.0f)
          .To(14.5f, 14.0f)
          .To(14.5f, 20.5f)
          .Stroke();
      break;
    case NuiGuideUI::Choice::kAchievements:
      pen.To(17.0f, 4.0f).Arc(12.0f, 9.0f, 5.0f, 0.0f, kPi).To(7.0f, 4.0f);
      pen.Stroke(true);
      pen.Arc(7.0f, 7.5f, 3.0f, 0.5f * kPi, 1.5f * kPi).Stroke();
      pen.Arc(17.0f, 7.5f, 3.0f, -0.5f * kPi, 0.5f * kPi).Stroke();
      pen.Line(12.0f, 14.0f, 12.0f, 20.0f);
      pen.Line(8.0f, 20.0f, 16.0f, 20.0f);
      break;
    case NuiGuideUI::Choice::kSignIn:
      DrawPerson(pen, 12.0f, 12.0f);
      break;
    case NuiGuideUI::Choice::kTuner: {
      constexpr float kKnob = 2.3f;
      constexpr ImVec2 kKnobs[] = {
          {15.0f, 6.0f}, {8.0f, 12.0f}, {17.0f, 18.0f}};
      for (const ImVec2& knob : kKnobs) {
        pen.Line(3.0f, knob.y, knob.x - kKnob, knob.y);
        pen.Line(knob.x + kKnob, knob.y, 21.0f, knob.y);
        pen.Circle(knob.x, knob.y, kKnob);
      }
      break;
    }
  }
}

}  // namespace

NuiGuideUI::NuiGuideUI(xe::ui::ImGuiDrawer* imgui_drawer,
                       xe::hid::InputSystem* input_system, std::string title,
                       std::vector<Tile> tiles,
                       const std::optional<Player>& player)
    : XamGamepadDialog(imgui_drawer, input_system),
      title_(std::move(title)),
      tiles_(std::move(tiles)),
      popup_id_(fmt::format("###NuiGuide{}", GetWindowId())) {
  assert_false(tiles_.empty());
  if (player) {
    has_player_ = true;
    gamertag_ = player->gamertag;
    gamerscore_ = player->gamerscore;
    if (!player->picture.empty()) {
      picture_ = imgui_drawer->LoadImGuiIcon(player->picture);
    }
  }
}

NuiGuideUI::NuiGuideUI(xe::ui::ImGuiDrawer* imgui_drawer,
                       xe::hid::InputSystem* input_system, std::string title,
                       std::string text, std::vector<Tile> tiles)
    : NuiGuideUI(imgui_drawer, input_system, std::move(title), std::move(tiles),
                 std::nullopt) {
  text_ = std::move(text);
}

NuiGuideUI::~NuiGuideUI() {
  if (picture_) {
    // The frame the dialog closes in may still draw it.
    imgui_drawer()->PostDeferredCallback(
        [picture = std::shared_ptr<xe::ui::ImmediateTexture>(
             std::move(picture_))]() {});
  }
}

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

void NuiGuideUI::Choose(size_t tile) {
  if (IsClosing()) {
    return;
  }
  chosen_tile_ = tile;
  ImGui::CloseCurrentPopup();
  Close();
}

void NuiGuideUI::OnDraw(ImGuiIO& io) {
  if (!has_opened_) {
    ImGui::OpenPopup(popup_id_.c_str());
    has_opened_ = true;
  }

  const bool question = !text_.empty();
  const float scale = std::min(io.DisplaySize.x / kLayoutSize.x,
                               io.DisplaySize.y / kLayoutSize.y);
  const ImVec2 layout = question ? kQuestionSize : kGuideSize;
  const ImVec2 size(std::round(layout.x * scale), std::round(layout.y * scale));
  // Every frame, so the panel follows resizes.
  ImGui::SetNextWindowPos(
      ImVec2(std::round((io.DisplaySize.x - size.x) * 0.5f),
             std::round((io.DisplaySize.y - size.y) * 0.5f)),
      ImGuiCond_Always);
  ImGui::SetNextWindowSize(size, ImGuiCond_Always);

  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1.0f, 1.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 0.0f);
  // The panel and the selected tile are drawn here.
  ImGui::PushStyleColor(ImGuiCol_PopupBg, IM_COL32_BLACK_TRANS);
  ImGui::PushStyleColor(ImGuiCol_NavCursor, IM_COL32_BLACK_TRANS);
  ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, IM_COL32(0, 0, 0, 158));

  if (ImGui::BeginPopupModal(popup_id_.c_str(), nullptr,
                             ImGuiWindowFlags_NoDecoration |
                                 ImGuiWindowFlags_NoMove |
                                 ImGuiWindowFlags_NoScrollWithMouse |
                                 ImGuiWindowFlags_NoSavedSettings)) {
    if (ImGui::IsKeyPressed(ImGuiKey_Escape) || ShouldCloseFromGamepad() ||
        close_requested_) {
      Choose(0);
    }

    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    const ImVec2 min = ImGui::GetWindowPos();
    const ImVec2 max(min.x + size.x, min.y + size.y);
    auto at = [min, scale](float x, float y) {
      return ImVec2(min.x + x * scale, min.y + y * scale);
    };

    draw_list->PushClipRectFullScreen();
    for (int32_t i = 12; i > 0; --i) {
      const float spread = float(i) * 3.0f * scale;
      const float drop = 10.0f * scale;
      draw_list->AddRectFilled(ImVec2(min.x - spread, min.y - spread + drop),
                               ImVec2(max.x + spread, max.y + spread + drop),
                               IM_COL32(0, 0, 0, 11), spread);
    }
    draw_list->PopClipRect();
    draw_list->AddRectFilledMultiColor(
        min, max, IM_COL32(0xF1, 0xF3, 0xF4, 255),
        IM_COL32(0xD8, 0xDC, 0xDF, 255), IM_COL32(0xB4, 0xBA, 0xBF, 255),
        IM_COL32(0xD2, 0xD6, 0xD9, 255));

    pointed_tile_ = -1;
    focused_tile_ = -1;
    kinect_cursor_.BeginFrame();
    if (question) {
      DrawText(draw_list, at(kMargin, 28.0f), 32.0f * scale, kTextColor,
               title_);
      DrawText(draw_list, at(kMargin, 78.0f), 22.0f * scale, kQuietTextColor,
               text_);
      DrawTiles(at(kMargin, 156.0f),
                ImVec2((layout.x - 2.0f * kMargin) * scale, 190.0f * scale),
                scale);
    } else {
      const float title_size = 32.0f * scale;
      DrawText(draw_list,
               ImVec2(max.x - kMargin * scale - TextWidth(title_size, title_),
                      min.y + 26.0f * scale),
               title_size, kTextColor, title_);
      if (has_player_) {
        DrawPlayer(at(kMargin, 96.0f), scale);
      }
      const float tiles_left = has_player_ ? 250.0f : kMargin;
      DrawTiles(
          at(tiles_left, 96.0f),
          ImVec2((layout.x - tiles_left - kMargin) * scale, 380.0f * scale),
          scale);

      const float footer_size = 20.0f * scale;
      const float footer_y = max.y - 52.0f * scale;
      if (kinect_cursor_.enabled()) {
        DrawText(draw_list, ImVec2(min.x + kMargin * scale, footer_y),
                 footer_size, kQuietTextColor,
                 "Hold your hand over a tile to choose it");
      }
      const std::string clock = ClockText();
      DrawText(draw_list,
               ImVec2(max.x - kMargin * scale - TextWidth(footer_size, clock),
                      footer_y),
               footer_size, kQuietTextColor, clock);
    }
    const int32_t held = kinect_cursor_.EndFrame(44.0f * scale);
    // Shown from the next frame on: what the hand is over, else the mouse,
    // else a controller's or the keyboard's choice.
    const int32_t selected = kinect_cursor_.hovered() >= 0
                                 ? kinect_cursor_.hovered()
                             : pointed_tile_ >= 0 ? pointed_tile_
                                                  : focused_tile_;
    if (selected >= 0) {
      selected_tile_ = size_t(selected);
    }
    if (held >= 0 && size_t(held) < tiles_.size()) {
      Choose(size_t(held));
    }
    ImGui::EndPopup();
  } else {
    Close();
  }

  ImGui::PopStyleColor(3);
  ImGui::PopStyleVar(4);
}

void NuiGuideUI::DrawPlayer(ImVec2 origin, float scale) const {
  ImDrawList* draw_list = ImGui::GetWindowDrawList();
  const float picture_size = 140.0f * scale;
  const ImVec2 end(origin.x + picture_size, origin.y + picture_size);
  draw_list->AddRectFilled(origin, end, IM_COL32_WHITE);
  if (picture_) {
    draw_list->AddImage(reinterpret_cast<ImTextureID>(picture_.get()), origin,
                        end);
  } else {
    IconPen pen(draw_list,
                ImVec2((origin.x + end.x) * 0.5f, (origin.y + end.y) * 0.5f),
                92.0f * scale, IM_COL32(0x8A, 0x93, 0x99, 0xFF));
    DrawPerson(pen, 12.0f, 12.0f);
  }
  draw_list->AddRect(origin, end, IM_COL32(0xAA, 0xB0, 0xB5, 0xFF), 0.0f,
                     std::max(1.0f, scale));
  DrawText(draw_list, ImVec2(origin.x, end.y + 14.0f * scale), 24.0f * scale,
           kTextColor, gamertag_);
  DrawText(draw_list, ImVec2(origin.x, end.y + 46.0f * scale), 20.0f * scale,
           kQuietTextColor, WithSeparators(gamerscore_) + " G");
}

void NuiGuideUI::DrawTiles(ImVec2 position, ImVec2 size, float scale) {
  // One row of up to two, else the first two in the top row, the first one
  // twice as wide, and the rest filling the row under them.
  const float gap = kTileGap * scale;
  const size_t top_count = std::min<size_t>(tiles_.size(), 2);
  const size_t bottom_count = tiles_.size() - top_count;
  const float row_height = bottom_count ? (size.y - gap) * 0.5f : size.y;
  if (!bottom_count) {
    const float width =
        (size.x - gap * float(top_count - 1)) / float(top_count);
    for (size_t i = 0; i < top_count; ++i) {
      DrawTile(i, ImVec2(position.x + float(i) * (width + gap), position.y),
               ImVec2(width, row_height), scale);
    }
    return;
  }
  const float third = (size.x - gap * 2.0f) / 3.0f;
  const float first_width = third * 2.0f + gap;
  DrawTile(0, position, ImVec2(first_width, row_height), scale);
  DrawTile(1, ImVec2(position.x + first_width + gap, position.y),
           ImVec2(third, row_height), scale);
  const float width =
      (size.x - gap * float(bottom_count - 1)) / float(bottom_count);
  for (size_t i = 0; i < bottom_count; ++i) {
    DrawTile(top_count + i,
             ImVec2(position.x + float(i) * (width + gap),
                    position.y + row_height + gap),
             ImVec2(width, row_height), scale);
  }
}

void NuiGuideUI::DrawTile(size_t index, ImVec2 position, ImVec2 size,
                          float scale) {
  const Tile& tile = tiles_[index];
  ImGui::SetCursorScreenPos(position);
  ImGui::PushID(int(index));
  if (ImGui::InvisibleButton("##Tile", size, ImGuiButtonFlags_EnableNav)) {
    Choose(index);
  }
  ImGui::PopID();
  if (index == 0) {
    ImGui::SetItemDefaultFocus();
  }
  kinect_cursor_.TrackItem(int32_t(index));
  if (ImGui::IsItemHovered()) {
    pointed_tile_ = int32_t(index);
  }
  if (ImGui::IsItemFocused()) {
    focused_tile_ = int32_t(index);
  }
  const bool selected = selected_tile_ == index;

  ImDrawList* draw_list = ImGui::GetWindowDrawList();
  const ImVec2 end(position.x + size.x, position.y + size.y);
  const ImU32 top = selected ? IM_COL32(0x77, 0xB8, 0x2E, 0xFF)
                             : IM_COL32(0x56, 0x5E, 0x65, 0xFF);
  const ImU32 bottom = selected ? IM_COL32(0x54, 0x90, 0x18, 0xFF)
                                : IM_COL32(0x43, 0x4A, 0x50, 0xFF);
  if (selected) {
    const float edge = 2.0f * scale;
    draw_list->AddRectFilled(ImVec2(position.x - edge, position.y - edge),
                             ImVec2(end.x + edge, end.y + edge), bottom);
    draw_list->AddRectFilled(position, end, IM_COL32_WHITE);
    const float border = 4.0f * scale;
    draw_list->AddRectFilledMultiColor(
        ImVec2(position.x + border, position.y + border),
        ImVec2(end.x - border, end.y - border), top, top, bottom, bottom);
  } else {
    draw_list->AddRectFilledMultiColor(position, end, top, top, bottom, bottom);
  }
  DrawIcon(draw_list, tile.choice,
           ImVec2((position.x + end.x) * 0.5f, position.y + size.y * 0.39f),
           68.0f * scale, IM_COL32_WHITE);
  DrawText(draw_list, ImVec2(position.x + 20.0f * scale, end.y - 44.0f * scale),
           24.0f * scale, IM_COL32_WHITE, tile.label);
}

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe
