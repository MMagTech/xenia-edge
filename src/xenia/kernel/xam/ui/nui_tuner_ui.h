/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_UI_NUI_TUNER_UI_H_
#define XENIA_KERNEL_XAM_UI_NUI_TUNER_UI_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "xenia/kernel/xam/ui/nui_panel_ui.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

// The Kinect Tuner's choice of what to tune.
class NuiTunerMenuUI final : public NuiPanelUI {
 public:
  // The last label is the one that closes it.
  NuiTunerMenuUI(xe::ui::ImGuiDrawer* imgui_drawer,
                 xe::hid::InputSystem* input_system,
                 std::vector<std::string> labels);

  // The label chosen.
  size_t chosen() const { return chosen_; }

 private:
  ~NuiTunerMenuUI() override = default;

  void DrawPanel(ImGuiIO& io) override;
  void OnTile(int32_t id) override;
  void OnBack() override { OnTile(int32_t(labels_.size()) - 1); }

  std::string GetLogTitle() const override { return "Kinect Tuner"; }

  std::vector<std::string> labels_;
  size_t chosen_;
};

// The Kinect Tuner's play space step: what it will do, then that it is at it,
// then what came of it.
class NuiTunerUI final : public NuiPanelUI {
 public:
  // Where the step leaves its result, from any thread, whether the screen is
  // still there or not.
  class Result {
   public:
    void Set(std::string text) {
      std::lock_guard<std::mutex> lock(mutex_);
      text_ = std::move(text);
    }
    std::optional<std::string> Get() {
      std::lock_guard<std::mutex> lock(mutex_);
      return text_;
    }

   private:
    std::mutex mutex_;
    std::optional<std::string> text_;
  };

  // start: begins the step, which sets the result when it's done. False if it
  // couldn't begin.
  NuiTunerUI(xe::ui::ImGuiDrawer* imgui_drawer,
             xe::hid::InputSystem* input_system, std::string back_label,
             std::function<bool(std::shared_ptr<Result>)> start);

 private:
  enum class Stage { kAsk, kWorking, kDone };
  enum : int32_t { kStart, kBack, kFinish };

  ~NuiTunerUI() override = default;

  void DrawPanel(ImGuiIO& io) override;
  void OnTile(int32_t id) override;
  // The step can't be stopped.
  void OnBack() override;

  std::string GetLogTitle() const override { return "Kinect Tuner"; }

  std::string back_label_;
  std::function<bool(std::shared_ptr<Result>)> start_;
  std::shared_ptr<Result> result_;
  Stage stage_ = Stage::kAsk;
  std::string result_text_;
};

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_UI_NUI_TUNER_UI_H_
