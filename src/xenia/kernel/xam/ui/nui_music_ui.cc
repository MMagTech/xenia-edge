/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/ui/nui_music_ui.h"

#include "xenia/base/string.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

NuiMusicUI::NuiMusicUI(xe::ui::ImGuiDrawer* imgui_drawer,
                       xe::hid::InputSystem* input_system,
                       apu::HostMediaSession* host_media)
    : NuiPanelUI(imgui_drawer, input_system, kWideSize),
      host_media_(host_media) {}

void NuiMusicUI::OnTile(int32_t id) {
  if (IsClosing()) {
    return;
  }
  if (id == kBack) {
    ClosePanel();
  } else if (id == kStop) {
    host_media_->Stop();
  } else if (id >= kFirstSource &&
             size_t(id - kFirstSource) < sources_.size()) {
    host_media_->Select(sources_[size_t(id - kFirstSource)].id);
  }
}

void NuiMusicUI::DrawPanel(ImGuiIO& io) {
  DrawTitle("Music");
  WriteText(kMargin, 32.0f, 24.0f, kTextColor, "Which app should play?");

  sources_ = host_media_->GetSources();
  bool any_selected = false;
  std::vector<ListRow> rows;
  for (const apu::HostMediaSource& source : sources_) {
    const apu::HostMedia& media = source.media;
    any_selected |= source.selected;
    ListRow& row = rows.emplace_back();
    row.label = xe::to_utf8(source.name);
    row.note = xe::to_utf8(media.title);
    if (!row.note.empty() && !media.artist.empty()) {
      row.note += ", " + xe::to_utf8(media.artist);
    }
    row.icon = Icon::kMusic;
    if (media.status == apu::HostMedia::Status::kPlaying) {
      row.icon = Icon::kPlay;
      row.state = "Playing";
    } else if (media.status == apu::HostMedia::Status::kPaused) {
      row.icon = Icon::kPause;
      row.state = "Paused";
    }
    row.lit = source.selected;
  }
  const Rect place = ListPlace();
  DrawList(io, place, rows, kFirstSource);
  if (rows.empty()) {
    WriteText(place.x + 24.0f, place.y + 24.0f, 22.0f, kQuietTextColor,
              "No music app is open.");
  }
  if (any_selected) {
    DrawTile(kStop, SideTile(0, 2), {.icon = Icon::kStop, .label = "Stop"});
  }
  DrawTile(kBack, SideTile(1, 2), {.icon = Icon::kBack, .label = "Back"});
  DrawFooter({});
}

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe
