/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_UI_NUI_DISC_UI_H_
#define XENIA_KERNEL_XAM_UI_NUI_DISC_UI_H_

#include <filesystem>
#include <string>
#include <vector>

#include "xenia/kernel/xam/ui/disc_swap_ui.h"
#include "xenia/kernel/xam/ui/nui_panel_ui.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

// Asks for another disc of a title that has several.
class NuiDiscUI final : public NuiPanelUI {
 public:
  // message: the title's own, with what was wrong with the last disc after
  // "ERROR:", as DiscSwapUI takes it. disc_number: the one it wants, 0 if that
  // isn't known.
  NuiDiscUI(xe::ui::ImGuiDrawer* imgui_drawer,
            xe::hid::InputSystem* input_system, const std::string& message,
            std::vector<DiscSwapUI::DiscInfo> discs, uint32_t disc_number);

  DiscSwapResult result() const { return result_; }
  const std::filesystem::path& selected_path() const { return selected_path_; }

 private:
  enum : int32_t { kBrowse, kCancel, kFirstDisc };

  ~NuiDiscUI() override = default;

  void Layout() override;
  void DrawPanel(ImGuiIO& io) override;
  void OnTile(int32_t id) override;

  std::string GetLogTitle() const override { return "Choose a disc"; }

  uint32_t disc_number_;
  std::string text_;
  std::string error_;
  std::vector<std::string> lines_;
  std::vector<DiscSwapUI::DiscInfo> discs_;
  DiscSwapResult result_ = DiscSwapResult::kCancelled;
  std::filesystem::path selected_path_;
};

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_UI_NUI_DISC_UI_H_
