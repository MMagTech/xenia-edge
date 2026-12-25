/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_IMGUI_KINECT_COLORS_H_
#define XENIA_UI_IMGUI_KINECT_COLORS_H_

#include "third_party/imgui/imgui.h"
#include "xenia/base/cvar.h"

DECLARE_bool(allow_nui_initialization);

namespace xe {
namespace ui {

// The Kinect screens' colors for a window that has its own, as long as this
// lives. Does nothing with Kinect switched off.
class ImGuiKinectColors {
 public:
  // After the window has pushed its own colors.
  ImGuiKinectColors() {
    if (!IsUsed()) {
      return;
    }
    Push(ImGuiCol_WindowBg, IM_COL32(0xDE, 0xE1, 0xE4, 0xFF));
    Push(ImGuiCol_Border, IM_COL32(0x43, 0x4A, 0x50, 0xFF));
    Push(ImGuiCol_TitleBg, IM_COL32(0x43, 0x4A, 0x50, 0xFF));
    Push(ImGuiCol_TitleBgActive, IM_COL32(0x43, 0x4A, 0x50, 0xFF));
    Push(ImGuiCol_Separator, IM_COL32(0xA6, 0xAD, 0xB2, 0xFF));
    Push(ImGuiCol_FrameBg, IM_COL32(0xF6, 0xF7, 0xF8, 0xFF));
    Push(ImGuiCol_FrameBgHovered, IM_COL32(0xE6, 0xF1, 0xD8, 0xFF));
    Push(ImGuiCol_FrameBgActive, IM_COL32(0xD2, 0xE7, 0xB8, 0xFF));
    Push(ImGuiCol_InputTextCursor, IM_COL32(0x2E, 0x34, 0x38, 0xFF));
    Push(ImGuiCol_CheckMark, kGreen);
    Push(ImGuiCol_CheckboxSelectedBg, IM_COL32(0xF6, 0xF7, 0xF8, 0xFF));
    Push(ImGuiCol_SliderGrab, kGreen);
    Push(ImGuiCol_SliderGrabActive, IM_COL32(0x77, 0xB8, 0x2E, 0xFF));
    Push(ImGuiCol_Button, IM_COL32(0xF6, 0xF7, 0xF8, 0xFF));
    Push(ImGuiCol_ButtonHovered, IM_COL32(0xD2, 0xE7, 0xB8, 0xFF));
    Push(ImGuiCol_ButtonActive, IM_COL32(0xB9, 0xD9, 0x92, 0xFF));
    Push(ImGuiCol_Header, IM_COL32(0x56, 0x5E, 0x65, 0xFF));
    Push(ImGuiCol_HeaderHovered, kGreen);
    Push(ImGuiCol_HeaderActive, IM_COL32(0x54, 0x90, 0x18, 0xFF));
    Push(ImGuiCol_PopupBg, IM_COL32(0xF6, 0xF7, 0xF8, 0xFF));
    Push(ImGuiCol_NavCursor, kGreen);
    // The title bar's, until BeginBody.
    Push(ImGuiCol_Text, IM_COL32_WHITE);
  }
  ~ImGuiKinectColors() { ImGui::PopStyleColor(count_); }
  ImGuiKinectColors(const ImGuiKinectColors&) = delete;
  ImGuiKinectColors& operator=(const ImGuiKinectColors&) = delete;

  static bool IsUsed() { return cvars::allow_nui_initialization; }

  // What is written over the parts of a window. |own|: the window's color.
  static ImVec4 Heading(const ImVec4& own) {
    return IsUsed() ? ImGui::ColorConvertU32ToFloat4(
                          IM_COL32(0x3F, 0x78, 0x0C, 0xFF))
                    : own;
  }

  // Around what is in the window, between its Begin and End.
  void BeginBody() const {
    if (count_) {
      ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(0x2E, 0x34, 0x38, 0xFF));
    }
  }
  void EndBody() const {
    if (count_) {
      ImGui::PopStyleColor();
    }
  }

  // ImGui::CollapsingHeader, readable on the dark bar.
  static bool CollapsingHeader(const char* label, ImGuiTreeNodeFlags flags) {
    if (!IsUsed()) {
      return ImGui::CollapsingHeader(label, flags);
    }
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32_WHITE);
    const bool open = ImGui::CollapsingHeader(label, flags);
    ImGui::PopStyleColor();
    return open;
  }

 private:
  static constexpr ImU32 kGreen = IM_COL32(0x5F, 0x9F, 0x20, 0xFF);

  void Push(ImGuiCol color, ImU32 value) {
    ImGui::PushStyleColor(color, value);
    ++count_;
  }

  int count_ = 0;
};

}  // namespace ui
}  // namespace xe

#endif  // XENIA_UI_IMGUI_KINECT_COLORS_H_
