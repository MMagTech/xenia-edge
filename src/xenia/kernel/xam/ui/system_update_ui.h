/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_UI_SYSTEM_UPDATE_UI_H_
#define XENIA_KERNEL_XAM_UI_SYSTEM_UPDATE_UI_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include "xenia/kernel/xam/ui/nui_panel_ui.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

// Offers to install the console's system update before a title that needs it,
// and shows the download and the install. For a controller, the mouse or the
// keyboard.
class SystemUpdateUI final : public NuiPanelUI {
 public:
  // One download and install, for the thread doing it and the screen, whether
  // the screen is still there or not.
  class Job {
   public:
    enum class Stage {
      kDownloading,
      kInstalling,
      kInstalled,
      kCancelled,
      kFailed,
    };
    struct State {
      Stage stage = Stage::kDownloading;
      // Bytes when downloading, else files.
      uint64_t done = 0;
      uint64_t total = 0;
      // What went wrong and what to do about it.
      std::string error;
    };

    void Report(Stage stage, uint64_t done, uint64_t total) {
      std::lock_guard<std::mutex> lock(mutex_);
      state_.stage = stage;
      state_.done = done;
      state_.total = total;
    }
    void Fail(std::string error) {
      std::lock_guard<std::mutex> lock(mutex_);
      state_.stage = Stage::kFailed;
      state_.error = std::move(error);
    }
    State state() const {
      std::lock_guard<std::mutex> lock(mutex_);
      return state_;
    }

    // Only a download stops for it.
    void Cancel() {
      std::lock_guard<std::mutex> lock(mutex_);
      cancel_requested_ = true;
    }
    bool is_cancel_requested() const {
      std::lock_guard<std::mutex> lock(mutex_);
      return cancel_requested_;
    }

   private:
    mutable std::mutex mutex_;
    State state_;
    bool cancel_requested_ = false;
  };

  // replaces_files: there are system files already, without all that is needed.
  // start: begins a job and returns at once.
  SystemUpdateUI(xe::ui::ImGuiDrawer* imgui_drawer,
                 xe::hid::InputSystem* input_system, bool replaces_files,
                 std::function<void(std::shared_ptr<Job>)> start);

  // Whether the update got installed. False when the player closed the screen.
  bool installed() const { return installed_; }

 private:
  enum : int32_t { kInstall, kClose, kCancel };

  ~SystemUpdateUI() override;

  void DrawPanel(ImGuiIO& io) override;
  void OnTile(int32_t id) override;
  void OnBack() override;

  std::string GetLogTitle() const override { return "Xbox 360 system update"; }

  void DrawChoice(std::string_view text, Icon icon, std::string label);
  void DrawBar(uint64_t done, uint64_t total);

  bool replaces_files_;
  std::function<void(std::shared_ptr<Job>)> start_;
  // Null before Install is chosen, and again after a cancelled download.
  std::shared_ptr<Job> job_;
  bool installed_ = false;
};

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_UI_SYSTEM_UPDATE_UI_H_
