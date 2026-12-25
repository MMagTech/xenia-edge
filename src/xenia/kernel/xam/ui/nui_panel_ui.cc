/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/ui/nui_panel_ui.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>

#include "third_party/fmt/include/fmt/chrono.h"
#include "third_party/fmt/include/fmt/format.h"
#include "third_party/imgui/imgui_internal.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

namespace {

constexpr ImVec2 kLayoutSize(1280.0f, 720.0f);
constexpr float kPi = 3.14159265f;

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
  void Dot(float x, float y) { Disc(x, y, 1.0f); }
  void Disc(float x, float y, float radius) {
    draw_list_->AddCircleFilled(At(x, y), radius * unit_, color_, 16);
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

}  // namespace

NuiPanelUI::NuiPanelUI(xe::ui::ImGuiDrawer* imgui_drawer,
                       xe::hid::InputSystem* input_system, ImVec2 size)
    : XamGamepadDialog(imgui_drawer, input_system),
      size_(size),
      popup_id_(fmt::format("###NuiPanel{}", GetWindowId())) {}

NuiPanelUI::~NuiPanelUI() = default;

void NuiPanelUI::ClosePanel() {
  if (IsClosing()) {
    return;
  }
  ImGui::CloseCurrentPopup();
  Close();
}

std::unique_ptr<xe::ui::ImmediateTexture> NuiPanelUI::LoadPicture(
    std::span<const uint8_t> png) {
  return png.empty() ? nullptr : imgui_drawer()->LoadImGuiIcon(png);
}

void NuiPanelUI::ReleasePicture(
    std::unique_ptr<xe::ui::ImmediateTexture> picture) {
  if (picture) {
    imgui_drawer()->PostDeferredCallback(
        [shared = std::shared_ptr<xe::ui::ImmediateTexture>(
             std::move(picture))]() {});
  }
}

void NuiPanelUI::OnDraw(ImGuiIO& io) {
  if (!has_opened_) {
    ImGui::OpenPopup(popup_id_.c_str());
    has_opened_ = true;
  }

  // Every frame, so the panel follows resizes.
  scale_ = std::min(io.DisplaySize.x / kLayoutSize.x,
                    io.DisplaySize.y / kLayoutSize.y);
  const ImVec2 size(std::round(size_.x * scale_), std::round(size_.y * scale_));
  origin_ = ImVec2(std::round((io.DisplaySize.x - size.x) * 0.5f),
                   std::round((io.DisplaySize.y - size.y) * 0.5f));
  ImGui::SetNextWindowPos(origin_, ImGuiCond_Always);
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
    // The first tile is marked from the start, so A and Return choose it
    // without a direction pressed before.
    if (ImGui::IsWindowAppearing()) {
      ImGui::SetNavCursorVisible(true);
    }
    // The press that closed the screen before this one isn't for this one too.
    if (!back_released_) {
      back_released_ = !ImGui::IsKeyDown(ImGuiKey_Escape) &&
                       !ImGui::IsKeyDown(ImGuiKey_GamepadFaceRight) &&
                       !ImGui::IsKeyDown(ImGuiKey_GamepadBack);
    }
    if ((back_released_ &&
         (ImGui::IsKeyPressed(ImGuiKey_Escape) || ShouldCloseFromGamepad())) ||
        close_requested_) {
      close_requested_ = false;
      OnBack();
    }

    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    const ImVec2 min = origin_;
    const ImVec2 max(min.x + size.x, min.y + size.y);
    draw_list->PushClipRectFullScreen();
    for (int32_t i = 12; i > 0; --i) {
      const float spread = float(i) * 3.0f * scale_;
      const float drop = 10.0f * scale_;
      draw_list->AddRectFilled(ImVec2(min.x - spread, min.y - spread + drop),
                               ImVec2(max.x + spread, max.y + spread + drop),
                               IM_COL32(0, 0, 0, 11), spread);
    }
    draw_list->PopClipRect();
    draw_list->AddRectFilledMultiColor(
        min, max, IM_COL32(0xF1, 0xF3, 0xF4, 255),
        IM_COL32(0xD8, 0xDC, 0xDF, 255), IM_COL32(0xB4, 0xBA, 0xBF, 255),
        IM_COL32(0xD2, 0xD6, 0xD9, 255));

    // The selected tile is gone, or can't be pressed any more: start over from
    // the first one.
    starts_over_ =
        (start_requested_ || selected_is_gone_) && ImGui::IsWindowFocused();
    if (starts_over_) {
      first_tile_ = start_requested_ || selected_tile_ != starting_tile_
                        ? starting_tile_
                        : -1;
      selected_tile_ = first_tile_;
      start_requested_ = false;
      ImGui::SetNavCursorVisible(true);
    }
    pointed_tile_ = -1;
    focused_tile_ = -1;
    selected_is_gone_ = false;
    selected_is_drawn_ = false;
    kinect_cursor_.BeginFrame();
    DrawPanel(io);
    const int32_t held = kinect_cursor_.EndFrame(44.0f * scale_);
    // Shown from the next frame on: what the hand is over, else the mouse,
    // else a controller's or the keyboard's choice.
    const int32_t selected = kinect_cursor_.hovered() >= 0
                                 ? kinect_cursor_.hovered()
                             : pointed_tile_ >= 0 ? pointed_tile_
                                                  : focused_tile_;
    if (selected >= 0) {
      selected_tile_ = selected;
    } else {
      selected_is_gone_ = !selected_is_drawn_;
    }
    if (held >= 0 && !IsClosing()) {
      OnHandTile(held);
    }
    ImGui::EndPopup();
  } else {
    Close();
  }

  ImGui::PopStyleColor(3);
  ImGui::PopStyleVar(4);
}

float NuiPanelUI::TextWidth(float size, std::string_view text) {
  return ImGui::GetFont()
      ->CalcTextSizeA(size, FLT_MAX, 0.0f, text.data(),
                      text.data() + text.size())
      .x;
}

void NuiPanelUI::WriteText(float x, float y, float size, ImU32 color,
                           std::string_view text) const {
  ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), size * scale_, At(x, y),
                                      color, text.data(),
                                      text.data() + text.size());
}

void NuiPanelUI::WriteTextRight(float right, float y, float size, ImU32 color,
                                std::string_view text) const {
  ImVec2 position = At(right, y);
  position.x -= TextWidth(size * scale_, text);
  ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), size * scale_, position,
                                      color, text.data(),
                                      text.data() + text.size());
}

void NuiPanelUI::WriteTextWrapped(float x, float y, float width, float size,
                                  ImU32 color, std::string_view text,
                                  uint32_t max_lines) const {
  const ImVec2 position = At(x, y);
  const float font_size = size * scale_;
  const float wrap = width * scale_;
  ImVec4 clip(position.x, position.y, position.x + wrap,
              position.y + font_size * 1.25f * float(max_lines));
  ImGui::GetWindowDrawList()->AddText(
      ImGui::GetFont(), font_size, position, color, text.data(),
      text.data() + text.size(), wrap, max_lines ? &clip : nullptr);
}

void NuiPanelUI::DrawRect(const Rect& rect, ImU32 color) const {
  ImGui::GetWindowDrawList()->AddRectFilled(
      At(rect.x, rect.y), At(rect.x + rect.width, rect.y + rect.height), color);
}

void NuiPanelUI::DrawIcon(Icon icon, float center_x, float center_y, float size,
                          ImU32 color) const {
  IconPen pen(ImGui::GetWindowDrawList(), At(center_x, center_y), size * scale_,
              color);
  switch (icon) {
    case Icon::kNone:
      break;
    case Icon::kPlay:
      pen.To(7.0f, 4.0f).To(20.0f, 12.0f).To(7.0f, 20.0f).Stroke(true);
      break;
    case Icon::kHome:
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
    case Icon::kTrophy:
      pen.To(17.0f, 4.0f).Arc(12.0f, 9.0f, 5.0f, 0.0f, kPi).To(7.0f, 4.0f);
      pen.Stroke(true);
      pen.Arc(7.0f, 7.5f, 3.0f, 0.5f * kPi, 1.5f * kPi).Stroke();
      pen.Arc(17.0f, 7.5f, 3.0f, -0.5f * kPi, 0.5f * kPi).Stroke();
      pen.Line(12.0f, 14.0f, 12.0f, 20.0f);
      pen.Line(8.0f, 20.0f, 16.0f, 20.0f);
      break;
    case Icon::kPerson:
      pen.Circle(12.0f, 7.0f, 3.8f);
      pen.To(5.5f, 20.5f)
          .Arc(12.0f, 18.0f, 6.5f, kPi, 2.0f * kPi)
          .To(18.5f, 20.5f)
          .Stroke();
      pen.Dot(5.5f, 20.5f);
      pen.Dot(18.5f, 20.5f);
      break;
    case Icon::kSliders: {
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
    case Icon::kBack:
      pen.Line(4.5f, 12.0f, 19.5f, 12.0f);
      pen.To(11.0f, 5.5f).To(4.5f, 12.0f).To(11.0f, 18.5f).Stroke();
      pen.Dot(11.0f, 5.5f);
      pen.Dot(11.0f, 18.5f);
      break;
    case Icon::kUp:
    case Icon::kDown: {
      const float tip = icon == Icon::kUp ? 9.0f : 15.0f;
      const float ends = 24.0f - tip;
      pen.To(6.0f, ends).To(12.0f, tip).To(18.0f, ends).Stroke();
      pen.Dot(6.0f, ends);
      pen.Dot(18.0f, ends);
      break;
    }
    case Icon::kEye:
      // Two arcs meeting at the corners.
      pen.Arc(12.0f, 18.5f, 11.5f, 1.194f * kPi, 1.806f * kPi)
          .Arc(12.0f, 5.5f, 11.5f, 0.194f * kPi, 0.806f * kPi)
          .Stroke(true);
      pen.Circle(12.0f, 12.0f, 2.3f);
      break;
    case Icon::kMore:
      pen.Disc(5.0f, 12.0f, 2.0f);
      pen.Disc(12.0f, 12.0f, 2.0f);
      pen.Disc(19.0f, 12.0f, 2.0f);
      break;
    case Icon::kDownload:
      pen.Line(12.0f, 4.0f, 12.0f, 16.0f);
      pen.To(7.0f, 11.0f).To(12.0f, 16.0f).To(17.0f, 11.0f).Stroke();
      pen.Dot(7.0f, 11.0f);
      pen.Dot(17.0f, 11.0f);
      pen.To(4.0f, 17.0f)
          .To(4.0f, 20.0f)
          .To(20.0f, 20.0f)
          .To(20.0f, 17.0f)
          .Stroke();
      pen.Dot(4.0f, 17.0f);
      pen.Dot(20.0f, 17.0f);
      break;
    case Icon::kClose:
      pen.Line(6.0f, 6.0f, 18.0f, 18.0f);
      pen.Line(18.0f, 6.0f, 6.0f, 18.0f);
      break;
    case Icon::kRetry:
      // Most of a circle, with an arrow head at its end.
      pen.Arc(12.0f, 12.0f, 8.0f, -0.25f * kPi, 1.4f * kPi).Stroke();
      pen.Dot(17.66f, 6.34f);
      pen.To(9.0f, 0.8f).To(9.53f, 4.39f).To(6.1f, 6.4f).Stroke();
      pen.Dot(9.0f, 0.8f);
      pen.Dot(6.1f, 6.4f);
      break;
    case Icon::kShirt:
      pen.To(8.5f, 3.5f)
          .To(3.0f, 6.0f)
          .To(3.0f, 11.0f)
          .To(6.5f, 11.0f)
          .To(6.5f, 20.5f)
          .To(17.5f, 20.5f)
          .To(17.5f, 11.0f)
          .To(21.0f, 11.0f)
          .To(21.0f, 6.0f)
          .To(15.5f, 3.5f)
          .Arc(12.0f, 3.5f, 3.5f, 0.0f, kPi)
          .Stroke(true);
      break;
    case Icon::kController:
      // The body, with a grip at each end of it.
      pen.Arc(7.0f, 9.5f, 4.0f, 1.0f * kPi, 1.5f * kPi)
          .Arc(17.0f, 9.5f, 4.0f, 1.5f * kPi, 2.0f * kPi)
          .To(22.0f, 16.5f)
          .Arc(19.8f, 17.0f, 2.2f, 0.0f, 0.75f * kPi)
          .To(15.5f, 14.5f)
          .To(8.5f, 14.5f)
          .Arc(4.2f, 17.0f, 2.2f, 0.25f * kPi, 1.0f * kPi)
          .Stroke(true);
      pen.Line(8.0f, 8.5f, 8.0f, 11.5f);
      pen.Line(6.5f, 10.0f, 9.5f, 10.0f);
      pen.Line(14.5f, 10.0f, 17.5f, 10.0f);
      break;
    case Icon::kPencil:
      pen.To(4.0f, 20.0f)
          .To(4.0f, 16.0f)
          .To(15.5f, 4.5f)
          .Arc(17.5f, 6.5f, 2.83f, 1.25f * kPi, 2.25f * kPi)
          .To(8.0f, 20.0f)
          .Stroke(true);
      pen.Line(13.0f, 7.0f, 17.0f, 11.0f);
      break;
  }
}

void NuiPanelUI::DrawPlayerPicture(xe::ui::ImmediateTexture* picture, float x,
                                   float y, float size) const {
  ImDrawList* draw_list = ImGui::GetWindowDrawList();
  const ImVec2 min = At(x, y);
  const ImVec2 max = At(x + size, y + size);
  draw_list->AddRectFilled(min, max, IM_COL32_WHITE);
  if (picture) {
    draw_list->AddImage(reinterpret_cast<ImTextureID>(picture), min, max);
  } else {
    DrawIcon(Icon::kPerson, x + size * 0.5f, y + size * 0.5f, size * 0.66f,
             IM_COL32(0x8A, 0x93, 0x99, 0xFF));
  }
  draw_list->AddRect(min, max, IM_COL32(0xAA, 0xB0, 0xB5, 0xFF), 0.0f,
                     std::max(1.0f, scale_));
}

std::string NuiPanelUI::ClockText() {
  const std::time_t now =
      std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  std::string text = fmt::format("{:%I:%M %p}", *std::localtime(&now));
  if (text.starts_with('0')) {
    text.erase(0, 1);
  }
  return text;
}

void NuiPanelUI::DrawTitle(std::string_view title) const {
  WriteTextRight(size_.x - kMargin, 26.0f, 32.0f, kTextColor, title);
}

void NuiPanelUI::DrawFooter(std::string_view hand_help) const {
  const float y = size_.y - 52.0f;
  if (kinect_cursor_.enabled()) {
    WriteText(kMargin, y, 20.0f, kQuietTextColor,
              kinect_cursor_.waits_for_move() ? "Move your hand to choose"
                                              : hand_help);
  }
  WriteTextRight(size_.x - kMargin, y, 20.0f, kQuietTextColor, ClockText());
}

void NuiPanelUI::DrawMoveHelp() const {
  if (kinect_cursor_.enabled() && kinect_cursor_.waits_for_move()) {
    WriteText(kMargin, size_.y - 28.0f, 18.0f, kQuietTextColor,
              "Move your hand to choose");
  }
}

bool NuiPanelUI::PlaceItem(int32_t id, const Rect& rect, bool enabled) {
  const ImVec2 position = At(rect.x, rect.y);
  const ImVec2 end = At(rect.x + rect.width, rect.y + rect.height);
  ImGui::SetCursorScreenPos(position);
  ImGui::PushID(id);
  ImGui::BeginDisabled(!enabled);
  const bool pressed = ImGui::InvisibleButton(
      "##Tile", ImVec2(end.x - position.x, end.y - position.y),
      ImGuiButtonFlags_EnableNav);
  ImGui::EndDisabled();
  ImGui::PopID();
  if (first_tile_ < 0 && enabled) {
    first_tile_ = id;
    if (selected_tile_ < 0) {
      selected_tile_ = id;
    }
  }
  if (first_tile_ == id) {
    if (starts_over_) {
      ImGui::FocusItem();
    } else {
      ImGui::SetItemDefaultFocus();
    }
  }
  if (ImGui::IsItemHovered()) {
    pointed_tile_ = id;
  }
  // A disabled one keeps the focus, but nothing presses it.
  if (enabled && ImGui::IsItemFocused()) {
    focused_tile_ = id;
  }
  selected_is_drawn_ |= enabled && selected_tile_ == id;
  return pressed && enabled && !IsClosing();
}

void NuiPanelUI::TrackHand(int32_t id, const Rect& rect, bool careful) {
  kinect_cursor_.TrackRect(id, At(rect.x, rect.y),
                           At(rect.x + rect.width, rect.y + rect.height),
                           careful);
}

void NuiPanelUI::DrawTileBack(const Rect& rect, bool selected, bool lit,
                              float opacity) const {
  const ImVec2 position = At(rect.x, rect.y);
  const ImVec2 end = At(rect.x + rect.width, rect.y + rect.height);
  ImDrawList* draw_list = ImGui::GetWindowDrawList();
  const bool green = selected || lit;
  const int32_t alpha = int32_t(opacity * 255.0f);
  const ImU32 top = green ? IM_COL32(0x77, 0xB8, 0x2E, alpha)
                          : IM_COL32(0x56, 0x5E, 0x65, alpha);
  const ImU32 bottom = green ? IM_COL32(0x54, 0x90, 0x18, alpha)
                             : IM_COL32(0x43, 0x4A, 0x50, alpha);
  if (selected) {
    const float edge = 2.0f * scale_;
    draw_list->AddRectFilled(ImVec2(position.x - edge, position.y - edge),
                             ImVec2(end.x + edge, end.y + edge), bottom);
    draw_list->AddRectFilled(position, end, IM_COL32_WHITE);
    const float border = 4.0f * scale_;
    draw_list->AddRectFilledMultiColor(
        ImVec2(position.x + border, position.y + border),
        ImVec2(end.x - border, end.y - border), top, top, bottom, bottom);
  } else {
    draw_list->AddRectFilledMultiColor(position, end, top, top, bottom, bottom);
  }
}

void NuiPanelUI::DrawTile(int32_t id, const Rect& rect, const TileLook& look) {
  const bool pressed = PlaceItem(id, rect);
  // Signing someone in by accident is worse than having to move once more.
  TrackHand(id, rect, look.is_player);
  DrawTileBack(rect, IsSelected(id));

  const float text_inset = 20.0f;
  const float text_width = rect.width - text_inset * 1.5f;
  // Smaller when it would be cut off, and shortened when that would be too
  // small to read.
  std::string label = look.label;
  constexpr float kSmallest = 17.0f;
  if (TextWidth(kSmallest * scale_, label) > text_width * scale_) {
    while (!label.empty() &&
           TextWidth(kSmallest * scale_, label + "...") > text_width * scale_) {
      // A whole character.
      while ((uint8_t(label.back()) & 0xC0) == 0x80) {
        label.pop_back();
      }
      label.pop_back();
    }
    label += "...";
  }
  auto fitting = [&](float size, const std::string& text) {
    const float width = TextWidth(size * scale_, text) / scale_;
    return width > text_width ? size * text_width / width : size;
  };
  const float label_bottom = look.note.empty() ? 44.0f : 66.0f;
  if (look.is_player) {
    // As large as fits over the text.
    const float size = std::min(112.0f, rect.height - label_bottom - 28.0f);
    DrawPlayerPicture(look.picture, rect.x + (rect.width - size) * 0.5f,
                      rect.y + (rect.height - label_bottom - size) * 0.5f,
                      size);
  } else if (look.picture) {
    constexpr float kPictureSize = 64.0f;
    const float x = rect.x + (rect.width - kPictureSize) * 0.5f;
    const float y = rect.y + (rect.height - label_bottom - kPictureSize) * 0.5f;
    ImGui::GetWindowDrawList()->AddImage(
        reinterpret_cast<ImTextureID>(look.picture), At(x, y),
        At(x + kPictureSize, y + kPictureSize));
  } else {
    DrawIcon(look.icon, rect.x + rect.width * 0.5f,
             rect.y + rect.height * 0.39f, 68.0f, IM_COL32_WHITE);
  }
  const float label_size = fitting(24.0f, label);
  WriteText(rect.x + text_inset,
            rect.y + rect.height - label_bottom + (24.0f - label_size),
            label_size, IM_COL32_WHITE, label);
  if (!look.note.empty()) {
    WriteText(rect.x + text_inset, rect.y + rect.height - 36.0f,
              fitting(17.0f, look.note), IM_COL32(255, 255, 255, 205),
              look.note);
  }

  if (pressed) {
    OnTile(id);
  }
}

std::string NuiPanelUI::WithSeparators(uint32_t number) {
  std::string text = std::to_string(number);
  for (int32_t i = int32_t(text.size()) - 3; i > 0; i -= 3) {
    text.insert(size_t(i), ",");
  }
  return text;
}

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe
