/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/ui/system_update_ui.h"

#include <algorithm>

#include "third_party/fmt/include/fmt/format.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

namespace {
constexpr float kTextTop = 76.0f;
constexpr float kTextSize = 21.0f;
constexpr float kTileTop = 186.0f;
constexpr float kTileHeight = 160.0f;
}  // namespace

SystemUpdateUI::SystemUpdateUI(xe::ui::ImGuiDrawer* imgui_drawer,
                               xe::hid::InputSystem* input_system,
                               bool replaces_files,
                               std::function<void(std::shared_ptr<Job>)> start)
    : NuiPanelUI(imgui_drawer, input_system, kSmallSize),
      replaces_files_(replaces_files),
      start_(std::move(start)) {}

SystemUpdateUI::~SystemUpdateUI() {
  if (job_) {
    job_->Cancel();
  }
}

void SystemUpdateUI::OnTile(int32_t id) {
  if (IsClosing()) {
    return;
  }
  switch (id) {
    case kInstall:
      if (!job_ || job_->state().stage == Job::Stage::kFailed) {
        job_ = std::make_shared<Job>();
        start_(job_);
      }
      break;
    case kCancel:
      if (job_) {
        job_->Cancel();
      }
      break;
    default:
      ClosePanel();
      break;
  }
}

void SystemUpdateUI::OnBack() {
  if (!job_ || job_->state().stage == Job::Stage::kFailed) {
    OnTile(kClose);
  } else {
    // An install runs to its end.
    OnTile(kCancel);
  }
}

void SystemUpdateUI::DrawChoice(std::string_view text, Icon icon,
                                std::string label) {
  const float width = panel_size().x - 2.0f * kMargin;
  WriteTextWrapped(kMargin, kTextTop, width, kTextSize, kQuietTextColor, text);
  const float half = (width - kTileGap) * 0.5f;
  DrawTile(kInstall, {kMargin, kTileTop, half, kTileHeight},
           {.icon = icon, .label = std::move(label)});
  DrawTile(kClose, {kMargin + half + kTileGap, kTileTop, half, kTileHeight},
           {.icon = Icon::kClose, .label = "Close"});
}

void SystemUpdateUI::DrawBar(uint64_t done, uint64_t total) {
  constexpr float kBarTop = 176.0f;
  constexpr float kBarHeight = 14.0f;
  const float width = panel_size().x - 2.0f * kMargin;
  const float part =
      total ? float(double(std::min(done, total)) / double(total)) : 0.0f;
  DrawRect({kMargin, kBarTop, width, kBarHeight},
           IM_COL32(0xA5, 0xAC, 0xB1, 0xFF));
  DrawRect({kMargin, kBarTop, width * part, kBarHeight}, kGreen);
}

void SystemUpdateUI::DrawPanel(ImGuiIO& io) {
  Job::State state;
  if (job_) {
    state = job_->state();
    if (state.stage == Job::Stage::kInstalled) {
      installed_ = true;
      ClosePanel();
    } else if (state.stage == Job::Stage::kCancelled) {
      job_.reset();
    }
  }
  const float width = panel_size().x - 2.0f * kMargin;
  WriteText(kMargin, 28.0f, 32.0f, kTextColor, "Xbox 360 system update");
  if (!job_) {
    DrawChoice(
        replaces_files_
            ? "This Kinect game needs files for avatars and voice that are "
              "missing from the installed system files. The free update from "
              "Microsoft (116 MB) puts them in and replaces the old files."
            : "This is a Kinect game. It needs the Xbox 360 system update for "
              "avatars and voice. The update is free, comes from Microsoft "
              "(116 MB) and is only installed once.",
        Icon::kDownload, "Install");
    return;
  }
  switch (state.stage) {
    case Job::Stage::kDownloading: {
      constexpr uint64_t kMegabyte = 1000000;
      const std::string text =
          state.total && state.done >= state.total
              ? std::string("Checking the update.")
              : fmt::format(
                    "Downloading the update from Microsoft. {} of {} MB",
                    state.done / kMegabyte,
                    (state.total + kMegabyte / 2) / kMegabyte);
      WriteTextWrapped(kMargin, kTextTop, width, kTextSize, kQuietTextColor,
                       text);
      DrawBar(state.done, state.total);
      DrawTile(kCancel, {kMargin, 226.0f, width, 120.0f},
               {.icon = Icon::kClose, .label = "Cancel"});
      break;
    }
    case Job::Stage::kInstalling:
    case Job::Stage::kInstalled:
      WriteTextWrapped(kMargin, kTextTop, width, kTextSize, kQuietTextColor,
                       "Installing. The game starts by itself when this is "
                       "done.");
      DrawBar(state.done, state.total);
      break;
    case Job::Stage::kFailed:
      DrawChoice(state.error, Icon::kRetry, "Try again");
      break;
    case Job::Stage::kCancelled:
      break;
  }
}

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe
