/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/ui/nui_tuner_ui.h"

#include <cmath>

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

namespace {
constexpr float kTileTop = 156.0f;
constexpr float kTileHeight = 190.0f;
}  // namespace

NuiTunerMenuUI::NuiTunerMenuUI(xe::ui::ImGuiDrawer* imgui_drawer,
                               xe::hid::InputSystem* input_system,
                               std::vector<std::string> labels)
    : NuiPanelUI(imgui_drawer, input_system, kWideSize),
      labels_(std::move(labels)),
      chosen_(labels_.size() - 1) {}

void NuiTunerMenuUI::OnTile(int32_t id) {
  if (IsClosing()) {
    return;
  }
  chosen_ = size_t(id);
  ClosePanel();
}

void NuiTunerMenuUI::DrawPanel(ImGuiIO& io) {
  DrawTitle("Kinect Tuner");
  WriteText(kMargin, 28.0f, 28.0f, kTextColor, "What do you want to tune?");
  // Two to a row.
  const size_t rows = (labels_.size() + 1) / 2;
  const float height = (380.0f - kTileGap * float(rows - 1)) / float(rows);
  for (size_t i = 0; i < labels_.size(); ++i) {
    const bool last = i + 1 == labels_.size();
    const bool alone = last && i % 2 == 0;
    const float full = panel_size().x - 2.0f * kMargin;
    const float width = alone ? full : (full - kTileGap) * 0.5f;
    DrawTile(
        int32_t(i),
        {kMargin + float(i % 2) * (width + kTileGap),
         96.0f + float(i / 2) * (height + kTileGap), width, height},
        {.icon = last ? Icon::kBack : Icon::kSliders, .label = labels_[i]});
  }
  DrawFooter("Hold your hand over a tile to choose it");
}

NuiTunerUI::NuiTunerUI(xe::ui::ImGuiDrawer* imgui_drawer,
                       xe::hid::InputSystem* input_system,
                       std::string back_label,
                       std::function<bool(std::shared_ptr<Result>)> start)
    : NuiPanelUI(imgui_drawer, input_system, kSmallSize),
      back_label_(std::move(back_label)),
      start_(std::move(start)),
      result_(std::make_shared<Result>()) {}

void NuiTunerUI::OnTile(int32_t id) {
  if (id == kStart && stage_ == Stage::kAsk) {
    if (start_(result_)) {
      stage_ = Stage::kWorking;
    } else {
      stage_ = Stage::kDone;
      result_text_ = "Kinect could not start. Nothing was saved.";
      WaitForMove();
    }
  } else if (id != kStart && stage_ != Stage::kWorking) {
    ClosePanel();
  }
}

void NuiTunerUI::OnBack() {
  if (stage_ != Stage::kWorking) {
    ClosePanel();
  }
}

void NuiTunerUI::DrawPanel(ImGuiIO& io) {
  if (stage_ == Stage::kWorking) {
    if (const auto text = result_->Get()) {
      stage_ = Stage::kDone;
      result_text_ = *text;
      WaitForMove();
    }
  }
  const float width = panel_size().x - 2.0f * kMargin;
  auto say = [&](std::string_view text) {
    WriteTextWrapped(kMargin, 76.0f, width, 21.0f, kQuietTextColor, text);
  };
  WriteText(kMargin, 28.0f, 32.0f, kTextColor, "Kinect Tuner");
  switch (stage_) {
    case Stage::kAsk: {
      say("Kinect will look for the floor and set its angle for your games. "
          "Keep the floor in front of it clear.");
      const float half = (width - kTileGap) * 0.5f;
      DrawTile(kStart, {kMargin, kTileTop, half, kTileHeight},
               {.icon = Icon::kPlay, .label = "Start"});
      DrawTile(kBack, {kMargin + half + kTileGap, kTileTop, half, kTileHeight},
               {.icon = Icon::kBack, .label = back_label_});
      DrawMoveHelp();
      break;
    }
    case Stage::kWorking: {
      say("Looking for the floor. Stay where you are, this takes a few "
          "seconds.");
      // How long it takes isn't known, so the bar only shows that it goes on.
      constexpr float kBarTop = 236.0f;
      constexpr float kBarHeight = 12.0f;
      const float part = width * 0.25f;
      const float along =
          0.5f - 0.5f * std::cos(float(ImGui::GetTime()) * 2.0f);
      DrawRect({kMargin, kBarTop, width, kBarHeight},
               IM_COL32(0xA5, 0xAC, 0xB1, 0xFF));
      DrawRect({kMargin + (width - part) * along, kBarTop, part, kBarHeight},
               kGreen);
      break;
    }
    case Stage::kDone:
      say(result_text_);
      DrawTile(kFinish, {kMargin, kTileTop, width, kTileHeight},
               {.icon = Icon::kBack, .label = back_label_});
      DrawMoveHelp();
      break;
  }
}

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe
