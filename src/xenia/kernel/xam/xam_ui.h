/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// Kinect parts started by dcwestra (https://github.com/dcwestra/xenia-edge).

#ifndef XENIA_KERNEL_XAM_XAM_UI_H_
#define XENIA_KERNEL_XAM_XAM_UI_H_

#include <algorithm>
#include <chrono>
#include <string>
#include <string_view>

#include "xenia/kernel/util/shim_utils.h"
#include "xenia/kernel/xam/xam.h"
#include "xenia/ui/imgui_dialog.h"
#include "xenia/ui/imgui_drawer.h"
#include "xenia/ui/imgui_gamepad_dialog.h"

namespace xe {
namespace hid {
class InputSystem;
}  // namespace hid
}  // namespace xe

namespace xe {
namespace kernel {
namespace xam {

// XAM dialog for a title. Holds the title's input while open and hides the
// buttons held when it closes until they're released.
class XamGamepadDialog : public xe::ui::ImGuiGamepadDialog {
 public:
  void set_close_callback(std::function<void()> close_callback) {
    close_callback_ = close_callback;
  }

 protected:
  XamGamepadDialog(xe::ui::ImGuiDrawer* imgui_drawer,
                   xe::hid::InputSystem* input_system)
      : xe::ui::ImGuiGamepadDialog(imgui_drawer, input_system, true) {}

  virtual ~XamGamepadDialog() {};

  void OnClose() override {
    if (close_callback_) {
      close_callback_();
    }
  }

 private:
  std::function<void()> close_callback_ = nullptr;
};

// A Kinect player's hand moving a cursor over a dialog's buttons, a hand held
// over one for a moment choosing it, as on a console.
class KinectCursor {
 public:
  // When a hand can choose something in a dialog that has just opened.
  enum class Start {
    kAtOnce,
    // Once it has moved from where it was: for a dialog a hand may be resting
    // over. A short move is enough for a button it wasn't over at first.
    kAfterMove,
    // And, for the button it was over, once it has left that one: for a dialog
    // that opens where the hand has just chosen something else, and with a
    // button that can't be taken back.
    kAfterLeaving,
  };
  void Enable(uint32_t tracking_id, Start start = Start::kAtOnce) {
    enabled_ = true;
    tracking_id_ = tracking_id;
    start_ = start;
  }
  bool enabled() const { return enabled_; }
  // Whether no hand is taken for now, as a controller is used on the dashboard.
  bool is_put_away() const { return put_away_; }

  // Inside the dialog's window, before its buttons.
  void BeginFrame();
  // Right after a button. careful: no short move is enough for it.
  void TrackItem(int32_t id, bool careful = false) {
    TrackRect(id, ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), careful);
  }
  // The same for a place on the screen, such as a button and what is around it.
  void TrackRect(int32_t id, const ImVec2& min, const ImVec2& max,
                 bool careful = false);
  // After the buttons: draws the cursor, and returns the button held long
  // enough, else -1. radius: of the ring around the hand, 0 to go by the
  // font.
  int32_t EndFrame(float radius = 0.0f);
  // The button under the hand as of the last EndFrame, else -1.
  int32_t hovered() const { return held_; }
  // Where the hand is on the screen. False when there is none.
  bool GetPosition(ImVec2& position) const {
    position = ImVec2(pos_x_, pos_y_);
    return active_;
  }
  // Whether a hand is there, and not below all it can point at, as that of an
  // arm that hangs down is.
  bool is_raised() const { return active_ && !is_lowered_; }
  // Whether a hand is there, but has yet to move before it can choose.
  bool waits_for_move() const { return active_ && waits_for_move_; }
  // Has the hand move again before it can choose, unless it could at once.
  void WaitForMove() {
    stale_hover_ = -2;
    resting_ = true;
    near_rest_ = true;
  }
  // Has the button under the hand held for the full time again.
  void RestartHold() { hold_start_ = std::chrono::steady_clock::now(); }

 private:
  bool enabled_ = false;
  bool put_away_ = false;
  uint32_t tracking_id_ = 0;
  bool active_ = false;
  float pos_x_ = 0.0f;
  float pos_y_ = 0.0f;
  // Of the ring around the hand, as of the last EndFrame.
  float radius_ = 0.0f;
  int32_t hovered_ = -1;
  bool hovered_careful_ = false;
  int32_t held_ = -1;
  Start start_ = Start::kAtOnce;
  // The button under the hand when the dialog opened, while the hand stays
  // on it; -2 before the hand's first frame.
  int32_t stale_hover_ = -2;
  // Unless it can choose at once: whether the hand is still where it was when
  // the dialog opened, and where that is.
  bool resting_ = true;
  // The same, but no more once it has made a short move.
  bool near_rest_ = true;
  // The button under the hand when the dialog opened.
  int32_t first_hover_ = -1;
  bool waits_for_move_ = false;
  bool is_lowered_ = false;
  float rest_x_ = 0.0f;
  float rest_y_ = 0.0f;
  std::chrono::steady_clock::time_point last_rest_;
  std::chrono::steady_clock::time_point last_near_rest_;
  float window_height_ = 0.0f;
  std::chrono::steady_clock::time_point hold_start_;
  std::chrono::steady_clock::time_point auto_start_;
  int32_t auto_button_ = -1;
};
// Shows a toast from any thread.
void ShowToast(KernelState* kernel_state, std::string title, std::string text);

class MessageBoxDialog : public XamGamepadDialog {
 public:
  MessageBoxDialog(xe::ui::ImGuiDrawer* imgui_drawer,
                   xe::hid::InputSystem* input_system, const std::string& title,
                   const std::string& description,
                   std::vector<std::string> buttons, uint32_t default_button)
      : XamGamepadDialog(imgui_drawer, input_system),
        title_(title),
        description_(description),
        buttons_(std::move(buttons)),
        default_button_(default_button),
        chosen_button_(default_button) {
    if (!title_.size()) {
      title_ = "Message Box";
    }
  }

  uint32_t chosen_button() const { return chosen_button_; }
  // Closed with B or Escape, without choosing a button
  bool cancelled() const { return cancelled_; }

  // Lets the hand of the Kinect player with the tracking ID (or any) choose
  // a button by holding a cursor over it, as on a console.
  void EnableKinectCursor(uint32_t tracking_id) {
    kinect_cursor_.Enable(tracking_id);
  }

  void OnDraw(ImGuiIO& io) override;
  virtual ~MessageBoxDialog() {}

 protected:
  std::string GetLogTitle() const override { return title_; }
  std::string GetLogText() const override;
  std::string GetLogResult() const override;

 private:
  void Choose(uint32_t button);

  bool has_opened_ = false;
  KinectCursor kinect_cursor_;
  std::string title_;
  std::string description_;
  std::vector<std::string> buttons_;
  uint32_t default_button_ = 0;
  uint32_t chosen_button_ = 0;
  bool cancelled_ = false;
};

class KeyboardInputDialog : public XamGamepadDialog {
 public:
  KeyboardInputDialog(xe::ui::ImGuiDrawer* imgui_drawer,
                      xe::hid::InputSystem* input_system, std::string& title,
                      std::string& description, std::string& default_text,
                      size_t max_length)
      : XamGamepadDialog(imgui_drawer, input_system),
        title_(title),
        description_(description),
        default_text_(default_text),
        max_chars_(max_length ? max_length - 1 : 0),
        text_buffer_() {
    if (!title_.size()) {
      if (!description_.size()) {
        title_ = "Keyboard Input";
      } else {
        title_ = description_;
        description_ = "";
      }
    }
    text_ = default_text;
    // A UTF-16 code unit takes at most 3 bytes of UTF-8.
    text_buffer_.resize(max_chars_ * 3 + 1);
    CopyText(default_text_);
  }
  virtual ~KeyboardInputDialog() {}

  const std::string& text() const { return text_; }
  bool cancelled() const { return cancelled_; }

  void OnDraw(ImGuiIO& io) override;

 protected:
  std::string GetLogTitle() const override { return title_; }
  std::string GetLogText() const override;
  std::string GetLogResult() const override;
  // Enters the default text, as pressing OK straight away would.
  void OnUnattendedDismiss() override {
    text_ = text_buffer_.data();
    cancelled_ = false;
  }

 private:
  // Copies the whole characters of |text| that fit in the title's buffer.
  void CopyText(std::string_view text);

  bool has_opened_ = false;
  bool focus_set_ = false;
  std::string title_;
  std::string description_;
  std::string default_text_;
  // UTF-16 code units the title's buffer holds, without the terminator.
  size_t max_chars_ = 0;
  std::vector<char> text_buffer_;
  std::string text_ = "";
  bool cancelled_ = true;
};

bool xeDrawProfileContent(xe::ui::ImGuiDrawer* imgui_drawer,
                          const uint64_t xuid, const uint8_t user_index,
                          const X_XAMACCOUNTINFO* account,
                          const xe::ui::ImmediateTexture* profile_icon,
                          std::function<bool()> context_menu,
                          std::function<void()> on_profile_change,
                          uint64_t* selected_xuid);

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif
