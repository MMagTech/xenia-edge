/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_UI_NUI_MUSIC_UI_H_
#define XENIA_KERNEL_XAM_UI_NUI_MUSIC_UI_H_

#include <cstdint>
#include <string>
#include <vector>

#include "xenia/apu/host_media_session.h"
#include "xenia/kernel/xam/ui/nui_panel_ui.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

// Which app of the computer plays the music.
class NuiMusicUI final : public NuiPanelUI {
 public:
  NuiMusicUI(xe::ui::ImGuiDrawer* imgui_drawer,
             xe::hid::InputSystem* input_system,
             apu::HostMediaSession* host_media);

 private:
  enum : int32_t { kBack, kStop, kFirstSource = 100 };

  ~NuiMusicUI() override = default;

  void DrawPanel(ImGuiIO& io) override;
  void OnTile(int32_t id) override;

  std::string GetLogTitle() const override { return "Music"; }

  apu::HostMediaSession* host_media_;
  // As of this frame.
  std::vector<apu::HostMediaSource> sources_;
};

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_UI_NUI_MUSIC_UI_H_
