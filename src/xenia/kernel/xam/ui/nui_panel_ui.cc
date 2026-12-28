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
#include "xenia/base/cvar.h"

DECLARE_bool(allow_nui_initialization);

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

namespace {

constexpr ImVec2 kLayoutSize(1280.0f, 720.0f);
constexpr float kPi = 3.14159265f;
constexpr float kFadeSeconds = 0.12f;
// A panel up this soon after the last one was drawn takes its place.
constexpr auto kNextPanelLimit = std::chrono::milliseconds(250);

// Has what was drawn from first to end show through.
void Fade(ImDrawList* draw_list, int first, int end, float opacity) {
  if (opacity >= 1.0f) {
    return;
  }
  for (int i = first; i < end; ++i) {
    ImU32& color = draw_list->VtxBuffer[i].col;
    const ImU32 alpha = (color & IM_COL32_A_MASK) >> IM_COL32_A_SHIFT;
    color = (color & ~IM_COL32_A_MASK) |
            (ImU32(float(alpha) * opacity) << IM_COL32_A_SHIFT);
  }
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

bool NuiPanelUI::IsUsed() { return cvars::allow_nui_initialization; }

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

void NuiPanelUI::Cover(XamGamepadDialog* dialog) {
  covered_ = std::make_shared<bool>(true);
  dialog->set_close_callback([covered = covered_]() { *covered = false; });
}

uint32_t NuiPanelUI::PressingController() const {
  for (uint32_t i = 0; input_system_ && i < XUserMaxUserCount; ++i) {
    hid::X_INPUT_STATE state;
    if (input_system_->GetStateForUI(i, 1, &state) == X_ERROR_SUCCESS &&
        (state.gamepad.buttons & hid::X_INPUT_GAMEPAD_A)) {
      return i;
    }
  }
  return XUserIndexAny;
}

void NuiPanelUI::OnDraw(ImGuiIO& io) {
  if (covered_) {
    if (*covered_) {
      return;
    }
    covered_.reset();
    has_opened_ = false;
    back_released_ = false;
    OnUncovered();
  }
  // Of any panel. UI thread.
  static std::chrono::steady_clock::time_point last_drawn;
  const auto now = std::chrono::steady_clock::now();
  if (!has_opened_) {
    ImGui::OpenPopup(popup_id_.c_str());
    has_opened_ = true;
    fade_ = 0.0f;
    page_fade_ = 1.0f;
    if (now - last_drawn < kNextPanelLimit) {
      // The title stays dimmed from one panel to the next.
      ImGui::GetCurrentContext()->DimBgRatio = 1.0f;
    }
  }
  last_drawn = now;
  const float fade_step = std::min(io.DeltaTime, 0.05f) / kFadeSeconds;
  fade_ = std::min(fade_ + fade_step, 1.0f);
  page_fade_ = std::min(page_fade_ + fade_step, 1.0f);

  // Every frame, so the panel follows resizes.
  scale_ = std::min(io.DisplaySize.x / kLayoutSize.x,
                    io.DisplaySize.y / kLayoutSize.y);
  Layout();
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
    const int panel_start = draw_list->VtxBuffer.Size;
    DrawPanelBack(draw_list, min, max, 3.0f * scale_, 10.0f * scale_);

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
    if (!mouse_rests_at_) {
      mouse_rests_at_ = io.MousePos;
    }
    mouse_is_used_ |= io.MousePos.x != mouse_rests_at_->x ||
                      io.MousePos.y != mouse_rests_at_->y;
    const int page_start = draw_list->VtxBuffer.Size;
    DrawPanel(io);
    Fade(draw_list, panel_start, page_start, fade_);
    Fade(draw_list, page_start, draw_list->VtxBuffer.Size, fade_ * page_fade_);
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
    // With a hand that points at nothing no tile is lit, until a controller or
    // the keyboard is used. A lowered hand doesn't point.
    const bool hand_points =
        kinect_cursor_.is_raised() && !kinect_cursor_.waits_for_move();
    bool key_is_down = false;
    for (int32_t key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_MouseLeft;
         ++key) {
      key_is_down |= ImGui::IsKeyDown(ImGuiKey(key));
    }
    if (key_is_down) {
      hand_leads_ = false;
    } else if (kinect_cursor_.hovered() >= 0 ||
               (hand_points && !hand_has_pointed_)) {
      hand_leads_ = true;
    }
    hand_has_pointed_ |= hand_points;
    selected_is_lit_ = !hand_points || !hand_leads_ ||
                       kinect_cursor_.hovered() >= 0 || pointed_tile_ >= 0;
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

std::vector<std::string> NuiPanelUI::WrapText(std::string_view text,
                                              float width, float size) const {
  std::vector<std::string> lines;
  const char* position = text.data();
  const char* end = position + text.size();
  while (position < end) {
    const char* line_end = std::find(position, end, '\n');
    // Always goes on by at least a character.
    const char* wrap =
        position == line_end
            ? line_end
            : ImGui::GetFont()->CalcWordWrapPosition(size * scale_, position,
                                                     line_end, width * scale_);
    const char* last = wrap;
    while (last > position && (last[-1] == ' ' || last[-1] == '\r')) {
      --last;
    }
    lines.emplace_back(position, last);
    if (wrap == line_end) {
      position = line_end + 1;
    } else {
      position = wrap;
      while (position < line_end && *position == ' ') {
        ++position;
      }
    }
  }
  while (!lines.empty() && lines.back().empty()) {
    lines.pop_back();
  }
  return lines;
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
  DrawIcon(ImGui::GetWindowDrawList(), icon, At(center_x, center_y),
           size * scale_, color);
}

void NuiPanelUI::DrawPanelBack(ImDrawList* draw_list, ImVec2 min, ImVec2 max,
                               float spread, float drop) {
  draw_list->PushClipRectFullScreen();
  for (int32_t i = 12; i > 0; --i) {
    const float edge = float(i) * spread;
    draw_list->AddRectFilled(ImVec2(min.x - edge, min.y - edge + drop),
                             ImVec2(max.x + edge, max.y + edge + drop),
                             IM_COL32(0, 0, 0, 11), edge);
  }
  draw_list->PopClipRect();
  draw_list->AddRectFilledMultiColor(min, max, IM_COL32(0xF1, 0xF3, 0xF4, 255),
                                     IM_COL32(0xD8, 0xDC, 0xDF, 255),
                                     IM_COL32(0xB4, 0xBA, 0xBF, 255),
                                     IM_COL32(0xD2, 0xD6, 0xD9, 255));
}

void NuiPanelUI::DrawIcon(ImDrawList* draw_list, Icon icon, ImVec2 center,
                          float size, ImU32 color) {
  IconPen pen(draw_list, center, size, color);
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
    case Icon::kPower:
      pen.Arc(12.0f, 13.0f, 8.0f, -0.28f * kPi, 1.28f * kPi).Stroke();
      pen.Line(12.0f, 3.0f, 12.0f, 11.5f);
      break;
    case Icon::kPersonAdd:
      pen.Circle(10.0f, 7.0f, 3.8f);
      pen.To(4.0f, 20.5f).Arc(10.0f, 18.0f, 6.0f, kPi, 1.75f * kPi).Stroke();
      pen.Dot(4.0f, 20.5f);
      pen.Dot(14.24f, 13.76f);
      pen.Line(18.0f, 15.0f, 18.0f, 21.0f);
      pen.Line(15.0f, 18.0f, 21.0f, 18.0f);
      break;
    case Icon::kPeople:
      pen.Circle(9.0f, 7.5f, 3.6f);
      pen.To(3.0f, 20.5f)
          .Arc(9.0f, 18.5f, 6.0f, kPi, 2.0f * kPi)
          .To(15.0f, 20.5f)
          .Stroke();
      pen.Dot(3.0f, 20.5f);
      pen.Dot(15.0f, 20.5f);
      // Half hidden behind the first.
      pen.Arc(15.5f, 7.5f, 3.6f, -0.5f * kPi, 0.5f * kPi).Stroke();
      pen.Arc(15.5f, 18.5f, 5.5f, 1.62f * kPi, 2.0f * kPi)
          .To(21.0f, 20.5f)
          .Stroke();
      pen.Dot(15.5f, 3.9f);
      pen.Dot(15.5f, 11.1f);
      pen.Dot(21.0f, 20.5f);
      break;
    case Icon::kSmile:
      pen.Circle(12.0f, 12.0f, 9.0f);
      pen.Disc(9.0f, 9.7f, 1.2f);
      pen.Disc(15.0f, 9.7f, 1.2f);
      pen.Arc(12.0f, 12.0f, 4.5f, 0.17f * kPi, 0.83f * kPi).Stroke();
      break;
    case Icon::kVolume:
      pen.To(3.0f, 9.0f)
          .To(6.5f, 9.0f)
          .To(11.0f, 5.0f)
          .To(11.0f, 19.0f)
          .To(6.5f, 15.0f)
          .To(3.0f, 15.0f)
          .Stroke(true);
      pen.Arc(11.5f, 12.0f, 4.5f, -0.25f * kPi, 0.25f * kPi).Stroke();
      pen.Arc(11.5f, 12.0f, 9.0f, -0.25f * kPi, 0.25f * kPi).Stroke();
      break;
    case Icon::kMusic:
      pen.Circle(6.0f, 17.5f, 2.8f);
      pen.Circle(16.5f, 17.5f, 2.8f);
      pen.To(8.8f, 17.5f)
          .To(8.8f, 4.5f)
          .To(19.3f, 4.5f)
          .To(19.3f, 17.5f)
          .Stroke();
      pen.Line(8.8f, 8.5f, 19.3f, 8.5f);
      break;
    case Icon::kFullscreen:
      for (const float x : {4.0f, 20.0f}) {
        for (const float y : {4.0f, 20.0f}) {
          const float inner_x = x < 12.0f ? x + 5.0f : x - 5.0f;
          const float inner_y = y < 12.0f ? y + 5.0f : y - 5.0f;
          pen.To(inner_x, y).To(x, y).To(x, inner_y).Stroke();
          pen.Dot(inner_x, y);
          pen.Dot(x, inner_y);
        }
      }
      break;
    case Icon::kGauge:
      pen.Circle(12.0f, 12.0f, 9.0f);
      pen.Disc(12.0f, 13.0f, 1.8f);
      pen.Line(12.0f, 13.0f, 15.5f, 9.0f);
      pen.Arc(12.0f, 13.0f, 5.5f, kPi, 1.5f * kPi).Stroke();
      break;
    case Icon::kSpinner:
      for (int32_t i = 0; i < 8; ++i) {
        const float angle = float(i) * 0.25f * kPi;
        const float x = std::cos(angle);
        const float y = std::sin(angle);
        pen.Line(12.0f + 5.0f * x, 12.0f + 5.0f * y, 12.0f + 8.5f * x,
                 12.0f + 8.5f * y);
      }
      break;
    case Icon::kCamera:
      pen.To(3.0f, 7.5f)
          .To(7.0f, 7.5f)
          .To(9.0f, 4.5f)
          .To(15.0f, 4.5f)
          .To(17.0f, 7.5f)
          .To(21.0f, 7.5f)
          .To(21.0f, 19.5f)
          .To(3.0f, 19.5f)
          .Stroke(true);
      pen.Circle(12.0f, 13.0f, 3.3f);
      break;
    case Icon::kPicture:
      pen.To(4.0f, 4.0f)
          .To(20.0f, 4.0f)
          .To(20.0f, 20.0f)
          .To(4.0f, 20.0f)
          .Stroke(true);
      pen.Disc(15.0f, 8.8f, 1.5f);
      pen.To(4.0f, 16.0f)
          .To(9.0f, 11.0f)
          .To(14.0f, 16.0f)
          .To(16.5f, 13.5f)
          .To(20.0f, 17.0f)
          .Stroke();
      break;
    case Icon::kBolt:
      pen.To(13.0f, 3.0f)
          .To(5.0f, 14.0f)
          .To(11.0f, 14.0f)
          .To(11.0f, 21.0f)
          .To(19.0f, 10.0f)
          .To(13.0f, 10.0f)
          .Stroke(true);
      break;
    case Icon::kCheck:
      pen.To(5.0f, 12.5f).To(10.0f, 17.5f).To(19.5f, 7.0f).Stroke();
      pen.Dot(5.0f, 12.5f);
      pen.Dot(19.5f, 7.0f);
      break;
    case Icon::kSend:
      pen.To(21.0f, 3.0f).To(3.0f, 10.5f).To(10.0f, 14.0f).To(13.5f, 21.0f);
      pen.Stroke(true);
      pen.Line(21.0f, 3.0f, 10.0f, 14.0f);
      break;
    case Icon::kMessage:
      pen.To(3.5f, 4.0f)
          .To(20.5f, 4.0f)
          .To(20.5f, 16.5f)
          .To(11.5f, 16.5f)
          .To(7.5f, 20.5f)
          .To(7.5f, 16.5f)
          .To(3.5f, 16.5f)
          .Stroke(true);
      pen.Line(8.0f, 8.5f, 16.0f, 8.5f);
      pen.Line(8.0f, 12.0f, 13.5f, 12.0f);
      break;
    case Icon::kInfo:
      pen.Circle(12.0f, 12.0f, 9.0f);
      pen.Line(12.0f, 11.5f, 12.0f, 16.5f);
      pen.Disc(12.0f, 7.8f, 1.3f);
      break;
    case Icon::kStop:
      pen.To(5.0f, 5.0f)
          .To(19.0f, 5.0f)
          .To(19.0f, 19.0f)
          .To(5.0f, 19.0f)
          .Stroke(true);
      break;
    case Icon::kPause:
      for (const float x : {5.5f, 14.0f}) {
        pen.To(x, 5.0f)
            .To(x + 4.5f, 5.0f)
            .To(x + 4.5f, 19.0f)
            .To(x, 19.0f)
            .Stroke(true);
      }
      break;
    case Icon::kDisc:
      pen.Circle(12.0f, 12.0f, 9.0f);
      pen.Disc(12.0f, 12.0f, 1.8f);
      pen.Arc(12.0f, 12.0f, 5.2f, kPi, 1.5f * kPi).Stroke();
      pen.Arc(12.0f, 12.0f, 5.2f, 0.0f, 0.5f * kPi).Stroke();
      break;
    case Icon::kBug:
      pen.Arc(12.0f, 11.0f, 5.0f, kPi, 2.0f * kPi)
          .Arc(12.0f, 15.0f, 5.0f, 0.0f, kPi)
          .Stroke(true);
      pen.Line(12.0f, 11.0f, 12.0f, 20.0f);
      pen.Line(7.0f, 11.0f, 17.0f, 11.0f);
      for (const float side : {-1.0f, 1.0f}) {
        pen.Line(12.0f + side * 5.0f, 14.0f, 12.0f + side * 9.0f, 14.0f);
        pen.Line(12.0f + side * 4.8f, 10.0f, 12.0f + side * 8.0f, 7.5f);
        pen.Line(12.0f + side * 4.3f, 17.5f, 12.0f + side * 7.5f, 20.5f);
        pen.Line(12.0f + side * 2.5f, 6.0f, 12.0f + side * 4.0f, 3.5f);
      }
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

void NuiPanelUI::DrawPlayer(xe::ui::ImmediateTexture* picture,
                            std::string_view gamertag,
                            uint32_t gamerscore) const {
  DrawPlayerPicture(picture, kMargin, 96.0f, 140.0f);
  WriteText(kMargin, 250.0f, 24.0f, kTextColor, gamertag);
  WriteText(kMargin, 282.0f, 20.0f, kQuietTextColor,
            WithSeparators(gamerscore) + " G");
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

void NuiPanelUI::DrawButtonHelp(float y,
                                std::initializer_list<ButtonHelp> help) const {
  constexpr float kTextSize = 20.0f;
  constexpr float kRadius = 14.0f;
  float x = kMargin;
  for (const ButtonHelp& entry : help) {
    const float center_y = y + kTextSize * 0.5f;
    ImGui::GetWindowDrawList()->AddCircleFilled(
        At(x + kRadius, center_y), kRadius * scale_,
        IM_COL32(0x43, 0x4A, 0x50, 0xFF), 32);
    const float letter = TextWidth(17.0f * scale_, entry.button) / scale_;
    WriteText(x + kRadius - letter * 0.5f, center_y - 8.5f, 17.0f,
              IM_COL32_WHITE, entry.button);
    x += 2.0f * kRadius + 8.0f;
    WriteText(x, y, kTextSize, kQuietTextColor, entry.label);
    x += TextWidth(kTextSize * scale_, entry.label) / scale_ + 24.0f;
  }
}

void NuiPanelUI::DrawFooter(
    std::string_view hand_help,
    std::initializer_list<ButtonHelp> button_help) const {
  const float y = size_.y - 52.0f;
  if (kinect_cursor_.enabled() && !kinect_cursor_.is_put_away()) {
    WriteText(kMargin, y, 20.0f, kQuietTextColor,
              kinect_cursor_.waits_for_move() ? "Move your hand to choose"
                                              : hand_help);
  } else {
    DrawButtonHelp(y, button_help);
  }
  WriteTextRight(size_.x - kMargin, y, 20.0f, kQuietTextColor, ClockText());
}

void NuiPanelUI::DrawMoveHelp() const {
  if (kinect_cursor_.enabled() && kinect_cursor_.waits_for_move()) {
    WriteText(kMargin, size_.y - 28.0f, 18.0f, kQuietTextColor,
              "Move your hand to choose");
  }
}

void NuiPanelUI::DrawSmallHelp(std::string_view hand_help) const {
  if (kinect_cursor_.enabled() && !kinect_cursor_.is_put_away()) {
    WriteText(kMargin, size_.y - 44.0f, 18.0f, kQuietTextColor,
              kinect_cursor_.waits_for_move() ? "Move your hand to choose"
                                              : hand_help);
  }
}

bool NuiPanelUI::PlaceItem(int32_t id, const Rect& rect, bool enabled,
                           bool keyboard_only) {
  const ImVec2 position = At(rect.x, rect.y);
  const ImVec2 end = At(rect.x + rect.width, rect.y + rect.height);
  ImGui::SetCursorScreenPos(position);
  // ImGui reports A and Return as the same press. Its input source is set from
  // the keys that are down before it moves the focus or presses anything.
  const bool by_controller =
      keyboard_only &&
      ImGui::GetCurrentContext()->NavInputSource == ImGuiInputSource_Gamepad;
  ImGui::PushID(id);
  ImGui::BeginDisabled(!enabled);
  if (by_controller) {
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
  }
  bool pressed = ImGui::InvisibleButton(
      "##Tile", ImVec2(end.x - position.x, end.y - position.y),
      ImGuiButtonFlags_EnableNav);
  if (by_controller) {
    ImGui::PopItemFlag();
  }
  ImGui::EndDisabled();
  ImGui::PopID();
  if (by_controller) {
    // As if it were disabled, but for the mouse.
    pressed &= ImGui::IsMouseReleased(0);
    enabled &= pressed;
  }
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
  const bool is_first_click =
      pressed && !mouse_is_used_ && ImGui::IsMouseReleased(0);
  mouse_is_used_ |= is_first_click;
  if (mouse_is_used_ && ImGui::IsItemHovered()) {
    pointed_tile_ = id;
  }
  // A disabled one keeps the focus, but nothing presses it.
  if (enabled && ImGui::IsItemFocused()) {
    focused_tile_ = id;
  }
  selected_is_drawn_ |= enabled && selected_tile_ == id;
  return pressed && enabled && !is_first_click && !IsClosing();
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

std::string NuiPanelUI::Shortened(std::string text, float size,
                                  float width) const {
  if (TextWidth(size * scale_, text) > width * scale_) {
    while (!text.empty() &&
           TextWidth(size * scale_, text + "...") > width * scale_) {
      // A whole character.
      while ((uint8_t(text.back()) & 0xC0) == 0x80) {
        text.pop_back();
      }
      text.pop_back();
    }
    text += "...";
  }
  return text;
}

void NuiPanelUI::DrawTile(int32_t id, const Rect& rect, const TileLook& look) {
  const bool pressed = PlaceItem(id, rect, true, look.keyboard_only);
  if (!look.keyboard_only) {
    // Signing someone in by accident is worse than having to move once more.
    TrackHand(id, rect, look.is_player || look.careful);
  }
  DrawTileFace(rect, look, IsSelected(id));
  if (pressed) {
    OnTile(id);
  }
}

void NuiPanelUI::DrawTileFace(const Rect& rect, const TileLook& look,
                              bool selected) const {
  const bool grayed = look.keyboard_only && !selected;
  DrawTileBack(rect, selected, false, grayed ? 0.36f : 1.0f);
  // Dark on the pale tile, to be read from across a room.
  const ImU32 color = grayed ? kQuietTextColor : IM_COL32_WHITE;

  const float text_inset = 20.0f;
  const float text_width = rect.width - text_inset * 1.5f;
  // Smaller when it would be cut off, and shortened when that would be too
  // small to read.
  const std::string label = Shortened(look.label, 17.0f, text_width);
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
    // Clear of the text on a low tile.
    const float size =
        rect.height < 130.0f ? (rect.height - label_bottom) * 0.66f : 68.0f;
    DrawIcon(look.icon, rect.x + rect.width * 0.5f,
             rect.y + rect.height * 0.39f, size, color);
  }
  if (!look.state.empty()) {
    WriteTextRight(rect.x + rect.width - text_inset, rect.y + 16.0f, 18.0f,
                   IM_COL32(255, 255, 255, 230), look.state);
  }
  const float label_size = fitting(24.0f, label);
  WriteText(rect.x + text_inset,
            rect.y + rect.height - label_bottom + (24.0f - label_size),
            label_size, color, label);
  if (!look.note.empty()) {
    WriteText(rect.x + text_inset, rect.y + rect.height - 36.0f,
              fitting(17.0f, look.note),
              grayed ? color : IM_COL32(255, 255, 255, 205), look.note);
  }
}

NuiPanelUI::Rect NuiPanelUI::ListPlace() const {
  return {kMargin, 96.0f, size_.x - 2.0f * kMargin - 248.0f, 380.0f};
}

NuiPanelUI::Rect NuiPanelUI::SideTile(size_t index, size_t count) const {
  const float height = (380.0f - kTileGap * float(count - 1)) / float(count);
  return {size_.x - kMargin - 234.0f,
          96.0f + float(index) * (height + kTileGap), 234.0f, height};
}

void NuiPanelUI::DrawList(ImGuiIO& io, const Rect& rect,
                          std::span<const ListRow> rows, int32_t first_id) {
  const size_t visible = size_t(rect.height / kListRowHeight);
  const size_t last_first = rows.size() > visible ? rows.size() - visible : 0;
  auto focus_row = [&](size_t row) {
    first_tile_ = selected_tile_ = first_id + int32_t(row);
    starts_over_ = true;
  };
  auto is_pressed = [](ImGuiKey key) {
    // As often as the focus moves while it is held.
    return ImGui::IsKeyPressed(key, ImGuiInputFlags_RepeatRateNavMove);
  };
  first_row_ = std::min(first_row_, last_first);
  const size_t first_before = first_row_;
  const int32_t selected = selected_tile_ - first_id;
  const bool row_selected = selected >= 0 && size_t(selected) < rows.size();
  // Past the last row shown the focus would leave the list.
  if (row_selected && size_t(selected) + 1 == first_row_ + visible &&
      first_row_ < last_first &&
      (is_pressed(ImGuiKey_DownArrow) ||
       is_pressed(ImGuiKey_GamepadDpadDown))) {
    ++first_row_;
    focus_row(size_t(selected) + 1);
  } else if (row_selected && size_t(selected) == first_row_ && first_row_ &&
             (is_pressed(ImGuiKey_UpArrow) ||
              is_pressed(ImGuiKey_GamepadDpadUp))) {
    --first_row_;
    focus_row(size_t(selected) - 1);
  } else if (io.MouseWheel != 0.0f) {
    first_row_ = io.MouseWheel > 0.0f
                     ? first_row_ - std::min<size_t>(first_row_, 1)
                     : std::min(first_row_ + 1, last_first);
    if (row_selected) {
      const size_t row =
          std::clamp(size_t(selected), first_row_, first_row_ + visible - 1);
      if (row != size_t(selected)) {
        focus_row(row);
      }
    }
  }

  // Glides there, and never by more than a row. Faster with the direction held,
  // or the focus would be out of sight before the rows are.
  const float target = float(first_row_);
  const float behind = std::abs(target - scroll_);
  if (first_row_ != first_before) {
    scrolls_fast_ = behind > 1.05f;
  }
  scroll_ = std::clamp(scroll_, target - 1.0f, target + 1.0f);
  scroll_ +=
      (target - scroll_) * (1.0f - std::exp(-std::min(io.DeltaTime, 0.1f) /
                                            (scrolls_fast_ ? 0.02f : 0.05f)));
  if (std::abs(target - scroll_) < 0.005f) {
    scroll_ = target;
    scrolls_fast_ = false;
  }

  DrawRect(rect, IM_COL32(255, 255, 255, 115));
  // With room for the edge of the selected row.
  constexpr float kEdge = 2.0f;
  ImGui::PushClipRect(
      At(rect.x - kEdge, rect.y - kEdge),
      At(rect.x + rect.width + kEdge, rect.y + rect.height + kEdge), true);
  const size_t end =
      std::min(size_t(std::ceil(scroll_)) + visible, rows.size());
  for (size_t i = size_t(scroll_); i < end; ++i) {
    const ListRow& row = rows[i];
    const int32_t id = first_id + int32_t(i);
    const Rect place = {rect.x, rect.y + (float(i) - scroll_) * kListRowHeight,
                        rect.width, kListRowHeight};
    // One on its way out is only drawn.
    const bool stays = i >= first_row_ && i < first_row_ + visible;
    const bool pressed = stays && PlaceItem(id, place);
    if (stays) {
      TrackHand(id, place);
    }
    const bool marked = IsSelected(id) || row.lit;
    if (marked || row.lit) {
      DrawTileBack(place, IsSelected(id), true);
    } else {
      DrawRect({place.x, place.y + kListRowHeight - 1.0f, place.width, 1.0f},
               IM_COL32(0xB4, 0xBA, 0xBF, 0xFF));
    }
    constexpr float kIconSize = 56.0f;
    const float icon_x = place.x + 12.0f;
    const float icon_y = place.y + 10.0f;
    if (row.picture) {
      ImGui::GetWindowDrawList()->AddImage(
          reinterpret_cast<ImTextureID>(row.picture), At(icon_x, icon_y),
          At(icon_x + kIconSize, icon_y + kIconSize), ImVec2(0.0f, 0.0f),
          ImVec2(1.0f, 1.0f),
          row.quiet ? IM_COL32(255, 255, 255, 150) : IM_COL32_WHITE);
    } else if (row.icon != Icon::kNone) {
      DrawRect({icon_x, icon_y, kIconSize, kIconSize},
               marked      ? IM_COL32(255, 255, 255, 80)
               : row.quiet ? IM_COL32(0x8A, 0x93, 0x99, 0xFF)
                           : kGreen);
      DrawIcon(row.icon, icon_x + kIconSize * 0.5f, icon_y + kIconSize * 0.5f,
               34.0f, IM_COL32_WHITE);
    }
    const float text_x = place.x + 84.0f;
    const float state_width =
        TextWidth(20.0f * scale_, row.state) / scale_ + 20.0f;
    const float text_width = place.x + place.width - state_width - 20.0f -
                             text_x - (last_first ? 12.0f : 0.0f);
    const ImU32 quiet = marked ? IM_COL32_WHITE : kQuietTextColor;
    WriteText(text_x, place.y + (row.note.empty() ? 27.0f : 13.0f), 22.0f,
              marked      ? IM_COL32_WHITE
              : row.quiet ? IM_COL32(0x62, 0x6B, 0x71, 0xFF)
                          : kTextColor,
              Shortened(row.label, 22.0f, text_width));
    if (!row.note.empty()) {
      WriteText(text_x, place.y + 43.0f, 17.0f, quiet,
                Shortened(row.note, 17.0f, text_width));
    }
    WriteTextRight(place.x + place.width - 20.0f - (last_first ? 8.0f : 0.0f),
                   place.y + 27.0f, 20.0f, quiet, row.state);
    if (pressed) {
      OnTile(id);
    }
  }
  ImGui::PopClipRect();
  // Stops at the ends, where a popup's focus would run round.
  const ImGuiDir direction = ImGui::GetCurrentContext()->NavMoveDir;
  if (row_selected &&
      ((selected == 0 && direction == ImGuiDir_Up) ||
       (size_t(selected) + 1 == rows.size() && direction == ImGuiDir_Down))) {
    ImGui::NavMoveRequestCancel();
  }
  if (last_first) {
    const float track = rect.height - 12.0f;
    const float bar =
        std::max(track * float(visible) / float(rows.size()), 24.0f);
    DrawRect({rect.x + rect.width - 11.0f,
              rect.y + 6.0f + (track - bar) * scroll_ / float(last_first), 6.0f,
              bar},
             IM_COL32(0x8A, 0x93, 0x99, 0xFF));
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
