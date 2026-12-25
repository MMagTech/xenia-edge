/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_UI_NUI_KEYBOARD_UI_H_
#define XENIA_KERNEL_XAM_UI_NUI_KEYBOARD_UI_H_

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

#include "xenia/kernel/xam/ui/keyboard_text.h"
#include "xenia/kernel/xam/ui/nui_panel_ui.h"

namespace xe {
namespace kernel {
namespace xam {

class ProfileManager;

namespace ui {

// The on-screen keyboard, in place of every box that asks for text while Kinect
// is switched on. A controller, a real keyboard or the mouse types. A hand can
// only press Cancel and Done: the console's keyboard took no hand at all
// (vk.xex 17559 imports nothing of Kinect's), and its keys are too small for
// one.
//
// The keys, their order and the controller's buttons are the console's, as read
// from vk.xex 17559: A types, B cancels, X erases, Y is a space, the shoulder
// buttons move the cursor, the triggers change to symbols and to accents, the
// left stick pressed is Caps, Start is Done.
class NuiKeyboardUI final : public NuiPanelUI {
 public:
  struct Request {
    // At the top right.
    std::string title;
    // What to enter, at the top left.
    std::string description;
    // The text at first.
    std::string text;
    // UTF-16 code units.
    size_t max_units = 0;
    // The first thing typed takes the text's place.
    bool highlighted = false;
    // Done is marked at first, not the first letter.
    bool start_on_done = false;
    // Shown as dots, and kept out of the log.
    bool hidden = false;
    // Only letters, digits and spaces.
    bool plain_only = false;
    // Whether the text can be entered as it is, null for any.
    std::function<bool(const std::string&)> is_valid;
    // Gets the text when the player is done, before the keyboard closes.
    std::function<void(const std::string&)> on_done;
  };

  NuiKeyboardUI(xe::ui::ImGuiDrawer* imgui_drawer,
                xe::hid::InputSystem* input_system, Request request);

  // Whether it takes the place of the emulator's own boxes.
  static bool IsUsed();
  // Asks for a gamertag and makes a profile of it. sign_in_first: signs the
  // profile in if it is the only one.
  static NuiKeyboardUI* ForNewProfile(xe::ui::ImGuiDrawer* imgui_drawer,
                                      xe::hid::InputSystem* input_system,
                                      ProfileManager* profile_manager,
                                      bool sign_in_first);
  // Asks for another gamertag for a profile and gives it to it. on_changed:
  // after it has another one.
  static NuiKeyboardUI* ForNewName(xe::ui::ImGuiDrawer* imgui_drawer,
                                   xe::hid::InputSystem* input_system,
                                   ProfileManager* profile_manager,
                                   uint64_t xuid,
                                   std::function<void()> on_changed);

  std::string text() const { return cancelled_ ? "" : text_.text(); }
  bool cancelled() const { return cancelled_; }

 private:
  // Cancel and Done first: the only ones a hand, and so
  // kinect_dialog_auto_buttons, can choose.
  enum : int32_t {
    kCancel,
    kDone,
    kBackspace,
    kSpace,
    kCursorLeft,
    kCursorRight,
    kSymbols,
    kAccents,
    kCaps,
    // Ten in a row, four rows.
    kFirstKey,
  };
  enum class Page { kLetters, kSymbols, kAccents };
  using Clock = std::chrono::steady_clock;

  ~NuiKeyboardUI() override = default;

  void DrawPanel(ImGuiIO& io) override;
  void OnTile(int32_t id) override;

  std::string GetLogTitle() const override { return request_.title; }
  std::string GetLogText() const override;
  std::string GetLogResult() const override;
  void OnUnattendedDismiss() override;

  // On the page that is shown.
  char32_t KeyCharacter(uint32_t index) const;
  bool IsAllowed(char32_t character) const;
  // Of the text, as it is shown.
  std::string ShownText(bool to_cursor) const;
  bool CanFinish() const;
  void Type(char32_t character);
  void Paste();
  void ChangePage(Page page);

  void ReadKeyboard(ImGuiIO& io);
  void ReadController(ImGuiIO& io);
  // Whether the hand has been over something it can't press for a moment.
  bool IsHandLost();

  void DrawHeading() const;
  void DrawTextLine();
  void DrawKeys();
  void DrawHelp();
  // One of the dark keys: a controller's button and what it does, side by side
  // or one over the other. arrow: beside the label, -1 left, 1 right.
  void DrawCommand(int32_t id, const Rect& rect, std::string_view button,
                   std::string_view label, bool enabled, bool lit = false,
                   int32_t arrow = 0);
  void DrawBadge(float x, float center_y, std::string_view button,
                 float opacity) const;
  static float BadgeWidth(std::string_view button);

  Request request_;
  KeyboardText text_;
  bool cancelled_ = true;
  Page page_ = Page::kLetters;
  bool caps_ = false;

  // Held since before the keyboard opened, or since it last did something.
  bool enter_held_ = true;
  bool left_trigger_held_ = true;
  bool right_trigger_held_ = true;
  // The left stick stands for the D-pad.
  ImGuiKey stick_direction_ = ImGuiKey_None;
  Clock::time_point stick_repeat_;

  // The last time a controller or a real keyboard was used.
  Clock::time_point last_used_;
  Clock::time_point last_change_;
  // Since when the hand has been over something it can't press.
  Clock::time_point hand_lost_since_;
  Clock::time_point hand_lost_last_;
};

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_UI_NUI_KEYBOARD_UI_H_
