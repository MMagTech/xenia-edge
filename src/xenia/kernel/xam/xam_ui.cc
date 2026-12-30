/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// Kinect parts started by dcwestra (https://github.com/dcwestra/xenia-edge).

#include "xenia/kernel/xam/xam_ui.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_set>
#include <vector>

#include "third_party/utfcpp/source/utf8.h"
#include "xenia/app/emulator_window.h"
#include "xenia/base/png_utils.h"
#include "xenia/base/string.h"
#include "xenia/base/system.h"
#include "xenia/base/utf8.h"
#include "xenia/hid/input_system.h"
#include "xenia/kernel/guest_scheduler.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/nui/nui_hud.h"
#include "xenia/kernel/nui/nui_identity.h"
#include "xenia/kernel/title_id_utils.h"
#include "xenia/kernel/util/shim_utils.h"
#include "xenia/kernel/xam/xam_content_device.h"
#include "xenia/kernel/xam/xam_private.h"
#include "xenia/kernel/xam/xam_state.h"
#include "xenia/kernel/xmodule.h"
#include "xenia/kernel/xthread.h"
#include "xenia/ui/file_picker.h"
#include "xenia/ui/imgui_dialog.h"
#include "xenia/ui/imgui_drawer.h"
#include "xenia/ui/imgui_guest_notification.h"
#include "xenia/ui/imgui_host_notification.h"

#include "xenia/kernel/xam/live_friends.h"
#include "xenia/kernel/xam/ui/create_profile_ui.h"
#include "xenia/kernel/xam/ui/friends_ui.h"
#include "xenia/kernel/xam/ui/game_achievements_ui.h"
#include "xenia/kernel/xam/ui/nui_achievements_ui.h"
#include "xenia/kernel/xam/ui/nui_friends_ui.h"
#include "xenia/kernel/xam/ui/nui_guide_ui.h"
#include "xenia/kernel/xam/ui/nui_keyboard_ui.h"
#include "xenia/kernel/xam/ui/nui_menu_ui.h"
#include "xenia/kernel/xam/ui/nui_message_box_ui.h"
#include "xenia/kernel/xam/ui/nui_passcode_ui.h"
#include "xenia/kernel/xam/ui/nui_players_ui.h"
#include "xenia/kernel/xam/ui/nui_profile_ui.h"
#include "xenia/kernel/xam/ui/nui_signin_ui.h"
#include "xenia/kernel/xam/ui/nui_tuner_ui.h"
#include "xenia/kernel/xam/ui/passcode_ui.h"
#include "xenia/kernel/xam/ui/signin_ui.h"

DEFINE_bool(storage_selection_dialog, false,
            "Show storage device selection dialog when the game requests it.",
            "UI");

DEFINE_string(kinect_dialog_auto_buttons, "",
              "For testing with a Kinect recording: the button to press (0 "
              "the first) in each Kinect dialog in turn, two seconds after it "
              "opens, comma-separated. In the Kinect sign-in, 0 keeps whoever "
              "is signed in (no button), 1 is Cancel and 2 on the profiles in "
              "turn. Empty leaves them to the player.",
              "Kernel");

DEFINE_bool(kinect_first_player_signed_in, false,
            "The first Kinect player a title asks about is the profile signed "
            "in as the first user (logged_profile_slot_0_xuid), without the "
            "sign-in screen. Everyone after them gets it, and \"Sign in\" in "
            "the Kinect Guide puts a wrong first player right. For front ends "
            "that know who is playing. Off, everyone is asked, as on the "
            "console.",
            "Kernel");

DECLARE_int32(license_mask);
DECLARE_bool(quit_on_title_exit);

// From a request's completion to XN_SYS_UI false. The UI counts as active
// until then and refuses a new request.
constexpr std::chrono::milliseconds kUIDelayMillis(300);

namespace xe {
namespace kernel {
namespace xam {

// Dialogs draw and register with the drawer as soon as they're constructed, so
// they're created on the UI thread together with their close callback.
template <typename T>
bool xeXamShowDialog(const std::function<T*()>& create_dialog,
                     std::function<void(T*)> close_callback,
                     xe::threading::Fence* closed_fence = nullptr) {
  xe::ui::WindowedAppContext& app_context =
      kernel_state()->emulator()->display_window()->app_context();
  return app_context.CallInUIThreadSynchronous([&]() {
    T* dialog = create_dialog();
    dialog->set_close_callback(
        [dialog, close_callback]() { close_callback(dialog); });
    if (closed_fence) {
      dialog->Then(closed_fence);
    }
  });
}

void ShowToast(KernelState* kernel_state, std::string title, std::string text) {
  auto* emulator = kernel_state->emulator();
  if (!emulator->display_window()) {
    return;
  }
  auto* imgui_drawer = emulator->imgui_drawer();
  emulator->display_window()->app_context().CallInUIThread(
      [imgui_drawer, title = std::move(title), text = std::move(text)]() {
        new xe::ui::HostNotificationWindow(imgui_drawer, title, text, 0);
      });
}

// TODO(gibbed): This is all one giant WIP that seems to work better than the
// previous immediate synchronous completion of dialogs.
//
// The deferred execution of dialog handling is done in such a way that there is
// a pre-, peri- (completion), and post- callback steps.
//
// pre();
// result = completion();
// CompleteOverlapped(result);
// post();
//
// There are games that are batshit insane enough to wait for the X_OVERLAPPED
// to be completed (ie not X_ERROR_PENDING) before creating a listener to
// receive a notification, which is why we have distinct pre- and post- steps.
//
// We deliberately delay the XN_SYS_UI = false notification to give games time
// to create a listener (if they're insane enough do this).
template <typename T>
X_RESULT xeXamDispatchDialog(std::function<T*()> create_dialog,
                             std::function<X_RESULT(T*)> close_callback,
                             uint32_t overlapped) {
  struct Completion {
    xe::threading::Fence closed;
    X_RESULT result = X_ERROR_FUNCTION_FAILED;
  };
  auto completion = std::make_shared<Completion>();
  if (!xeXamShowDialog<T>(
          create_dialog,
          [completion, close_callback](T* dialog) {
            completion->result = close_callback(dialog);
          },
          &completion->closed)) {
    kernel_state()->xam_state()->is_xam_dialog_present_.store(false);
    return X_ERROR_FUNCTION_FAILED;
  }

  auto pre = []() {
    kernel_state()->BroadcastNotification(kXNotificationSystemUI, true);
  };
  auto run = [completion]() -> X_RESULT {
    GuestScheduler::WaitOnFence(completion->closed);
    return completion->result;
  };
  auto post = []() {
    std::jthread t([] {
      xe::threading::Sleep(kUIDelayMillis);
      kernel_state()->xam_state()->is_xam_dialog_present_.store(false);
      kernel_state()->BroadcastNotification(kXNotificationSystemUI, false);
    });
    t.detach();
  };
  if (!overlapped) {
    pre();
    auto result = run();
    post();
    return result;
  } else {
    kernel_state()->CompleteOverlappedDeferred(run, overlapped, pre, post);
    return X_ERROR_IO_PENDING;
  }
}

template <typename T>
X_RESULT xeXamDispatchDialogEx(
    std::function<T*()> create_dialog,
    std::function<X_RESULT(T*, uint32_t&, uint32_t&)> close_callback,
    uint32_t overlapped) {
  struct Completion {
    xe::threading::Fence closed;
    X_RESULT result = X_ERROR_FUNCTION_FAILED;
    uint32_t extended_error = X_ERROR_FUNCTION_FAILED;
    uint32_t length = 0;
  };
  auto completion = std::make_shared<Completion>();
  if (!xeXamShowDialog<T>(
          create_dialog,
          [completion, close_callback](T* dialog) {
            completion->result = close_callback(
                dialog, completion->extended_error, completion->length);
          },
          &completion->closed)) {
    kernel_state()->xam_state()->is_xam_dialog_present_.store(false);
    return X_ERROR_FUNCTION_FAILED;
  }

  auto pre = []() {
    kernel_state()->BroadcastNotification(kXNotificationSystemUI, true);
  };
  auto run = [completion](uint32_t& extended_error,
                          uint32_t& length) -> X_RESULT {
    GuestScheduler::WaitOnFence(completion->closed);
    extended_error = completion->extended_error;
    length = completion->length;
    return completion->result;
  };
  auto post = []() {
    xe::threading::Sleep(kUIDelayMillis);
    kernel_state()->xam_state()->is_xam_dialog_present_.store(false);
    kernel_state()->BroadcastNotification(kXNotificationSystemUI, false);
  };
  if (!overlapped) {
    pre();
    uint32_t extended_error, length;
    auto result = run(extended_error, length);
    post();
    // TODO(gibbed): do something with extended_error/length?
    return result;
  } else {
    kernel_state()->CompleteOverlappedDeferredEx(run, overlapped, pre, post);
    return X_ERROR_IO_PENDING;
  }
}

X_RESULT xeXamDispatchWithoutDialog(std::function<X_RESULT()> run_callback,
                                    uint32_t overlapped) {
  auto pre = []() {
    kernel_state()->BroadcastNotification(kXNotificationSystemUI, true);
    xe::threading::Sleep(std::chrono::milliseconds(25));
  };
  auto post = []() {
    std::jthread t([]() {
      xe::threading::Sleep(kUIDelayMillis);
      kernel_state()->BroadcastNotification(kXNotificationSystemUI, false);
    });

    t.detach();
  };
  if (!overlapped) {
    pre();
    auto result = run_callback();
    post();
    return result;
  } else {
    kernel_state()->CompleteOverlappedDeferred(run_callback, overlapped, pre,
                                               post);
    return X_ERROR_IO_PENDING;
  }
}

template <typename T>
X_RESULT xeXamDispatchDialogAsync(std::function<T*()> create_dialog,
                                  std::function<void(T*)> close_callback,
                                  std::function<void()> finish = nullptr) {
  kernel_state()->BroadcastNotification(kXNotificationSystemUI, true);
  auto on_close = [close_callback, finish](T* dialog) {
    close_callback(dialog);

    // What the system still does after the dialog goes, such as enrolling a
    // Kinect player for Kinect ID, comes before the title hears it's closed.
    auto run = [finish]() -> void {
      if (finish) {
        finish();
      }
      xe::threading::Sleep(kUIDelayMillis);
      kernel_state()->xam_state()->is_xam_dialog_present_.store(false);
      kernel_state()->xam_state()->is_kinect_signin_present_.store(false);
      kernel_state()->BroadcastNotification(kXNotificationSystemUI, false);
    };

    std::thread thread(run);
    thread.detach();
  };
  if (!xeXamShowDialog<T>(create_dialog, on_close)) {
    kernel_state()->xam_state()->is_xam_dialog_present_.store(false);
    kernel_state()->xam_state()->is_kinect_signin_present_.store(false);
    kernel_state()->BroadcastNotification(kXNotificationSystemUI, false);
    return X_ERROR_FUNCTION_FAILED;
  }

  return X_ERROR_SUCCESS;
}

// Calls show with the class of the message box to use: with Kinect on the one
// in the look of our other screens, which a player can read from where they
// stand, else the emulator's own. Both are made and answer alike.
template <typename Show>
static auto WithMessageBox(Show show) {
  if (ui::NuiMessageBoxUI::IsUsed()) {
    return show.template operator()<ui::NuiMessageBoxUI>();
  }
  return show.template operator()<MessageBoxDialog>();
}

// For a box whose first button is the default, as a request of a title's.
// kinect_player: the tracking ID of the Kinect player whose hand can choose.
template <typename Close>
static X_RESULT ShowMessageBox(xe::ui::ImGuiDrawer* imgui_drawer,
                               xe::hid::InputSystem* input_system,
                               const std::string& title,
                               const std::string& text,
                               const std::vector<std::string>& buttons,
                               std::optional<uint32_t> kinect_player,
                               Close close, uint32_t overlapped) {
  return WithMessageBox([&]<typename Box>() {
    return xeXamDispatchDialog<Box>(
        [&]() {
          auto* dialog =
              new Box(imgui_drawer, input_system, title, text, buttons, 0);
          if (kinect_player) {
            dialog->EnableKinectCursor(*kinect_player);
          }
          return dialog;
        },
        close, overlapped);
  });
}

std::string MessageBoxDialog::GetLogText() const {
  std::string text = description_;
  for (size_t i = 0; i < buttons_.size(); ++i) {
    text += fmt::format("\n[{}] {}{}", i, buttons_[i],
                        i == default_button_ ? " (default)" : "");
  }
  return text;
}

std::string MessageBoxDialog::GetLogResult() const {
  return fmt::format(
      "button [{}] {}", chosen_button_,
      chosen_button_ < buttons_.size() ? buttons_[chosen_button_] : "");
}

std::string KeyboardInputDialog::GetLogText() const {
  return fmt::format("{}\nDefault text: \"{}\"", description_, default_text_);
}

std::string KeyboardInputDialog::GetLogResult() const {
  return cancelled_ ? "cancelled" : fmt::format("entered \"{}\"", text_);
}

void MessageBoxDialog::OnDraw(ImGuiIO& io) {
  if (!has_opened_) {
    ImGui::OpenPopup(title_.c_str());
    has_opened_ = true;
  }

  // Center every frame, a title can open one while the window is still being
  // resized at launch.
  ImVec2 center = ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f);
  ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 30.0f, 0.0f),
                           ImGuiCond_Always);

  if (ImGui::BeginPopupModal(title_.c_str(), nullptr,
                             ImGuiWindowFlags_AlwaysAutoResize)) {
    // Handle keyboard escape or gamepad B/Back to cancel
    if (ImGui::IsKeyPressed(ImGuiKey_Escape) || ShouldCloseFromGamepad()) {
      cancelled_ = true;
      ImGui::CloseCurrentPopup();
      Close();
    }

    if (description_.size()) {
      ImGui::TextWrapped("%s", description_.c_str());
    }

    kinect_cursor_.BeginFrame();
    if (kinect_cursor_.enabled()) {
      ImGui::TextDisabled("Hold your hand over a button to choose it.");
    }
    const ImVec2 button_size =
        kinect_cursor_.enabled()
            ? ImVec2(ImGui::GetFontSize() * 9.0f, ImGui::GetFontSize() * 3.0f)
            : ImVec2(0.0f, 0.0f);

    // Buttons - ImGui handles navigation, A button activates via ImGui
    for (size_t i = 0; i < buttons_.size(); ++i) {
      if (ImGui::Button(buttons_[i].c_str(), button_size)) {
        Choose(static_cast<uint32_t>(i));
      }
      kinect_cursor_.TrackItem(int32_t(i));
      // Set default focus on the default button
      if (i == default_button_) {
        ImGui::SetItemDefaultFocus();
      }
      ImGui::SameLine();
    }
    ImGui::Spacing();
    ImGui::Spacing();
    const int32_t held = kinect_cursor_.EndFrame();
    if (held >= 0 && uint32_t(held) < buttons_.size()) {
      Choose(uint32_t(held));
    }
    ImGui::EndPopup();
  } else {
    Close();
  }
}

// Whether anything on a controller is pressed, as far as a dialog hears of it.
static bool IsControllerUsed() {
  for (int key = ImGuiKey_GamepadStart; key <= ImGuiKey_GamepadRStickDown;
       ++key) {
    if (ImGui::IsKeyDown(ImGuiKey(key))) {
      return true;
    }
  }
  return false;
}

void KinectCursor::BeginFrame() {
  active_ = false;
  hovered_ = -1;
  hovered_careful_ = false;
  // The dashboard isn't told of a button pressed in a dialog.
  auto* nui = kernel_state()->nui();
  if (IsControllerUsed()) {
    nui->PutHandsAway();
  }
  if (!enabled_) {
    return;
  }
  put_away_ = nui->AreHandsAway();
  if (put_away_) {
    WaitForMove();
    return;
  }
  // The hand spans a little more than the dialog.
  float x, y;
  if (!kernel_state()->nui_hud()->GetHandCursor(tracking_id_, x, y)) {
    return;
  }
  const ImVec2 window_pos = ImGui::GetWindowPos();
  const ImVec2 window_size = ImGui::GetWindowSize();
  pos_x_ = window_pos.x + (x * 1.4f - 0.2f) * window_size.x;
  pos_y_ = window_pos.y + (y * 1.4f - 0.2f) * window_size.y;
  window_height_ = window_size.y;
  // Well below the dialog. The cursor is slow over the last bit to the end of
  // its range.
  is_lowered_ = y >= 0.95f;
  active_ = true;
}

void KinectCursor::TrackRect(int32_t id, const ImVec2& min, const ImVec2& max,
                             bool careful) {
  if (!active_) {
    return;
  }
  if (held_ >= 0 && hovered_ == held_) {
    return;
  }
  // No hand is still: the item it is on keeps it a little outside too, so that
  // a tremble doesn't start the hold over. By less than what is between two
  // tiles, or the ring would fill with the hand clearly on none of them. And by
  // the whole ring for the button the dialog opened under, as long as it can't
  // be chosen, or a tremble would count as having left it.
  const bool is_stale =
      id == stale_hover_ && (waits_for_move_ || start_ == Start::kAfterLeaving);
  const float margin = is_stale      ? radius_
                       : id == held_ ? radius_ * 0.25f
                                     : 0.0f;
  if (pos_x_ >= min.x - margin && pos_x_ < max.x + margin &&
      pos_y_ >= min.y - margin && pos_y_ < max.y + margin) {
    hovered_ = id;
    hovered_careful_ = careful;
  }
}

int32_t KinectCursor::EndFrame(float radius) {
  if (!enabled_) {
    return -1;
  }
  if (radius <= 0.0f) {
    radius = ImGui::GetFontSize() * 1.2f;
  }
  radius_ = radius;
  const auto now = std::chrono::steady_clock::now();
  // For testing with a Kinect recording, which can't aim at a button.
  if (!cvars::kinect_dialog_auto_buttons.empty()) {
    if (auto_start_ == std::chrono::steady_clock::time_point()) {
      auto_start_ = now;
      static uint32_t dialogs_opened = 0;
      const auto buttons =
          xe::utf8::split(cvars::kinect_dialog_auto_buttons, ",");
      if (dialogs_opened < buttons.size()) {
        auto_button_ = std::atoi(std::string(buttons[dialogs_opened]).c_str());
      }
      ++dialogs_opened;
    } else if (auto_button_ >= 0 &&
               now - auto_start_ > std::chrono::seconds(2)) {
      return auto_button_;
    }
  }
  if (!active_) {
    held_ = -1;
    return -1;
  }
  waits_for_move_ = false;
  if (start_ != Start::kAtOnce) {
    if (ImGui::IsWindowAppearing()) {
      // The box has no size yet, so no button can be under the hand.
      hovered_ = -1;
    } else if (stale_hover_ == -2) {
      stale_hover_ = hovered_;
      first_hover_ = hovered_;
      rest_x_ = pos_x_;
      rest_y_ = pos_y_;
    } else if (hovered_ != stale_hover_) {
      stale_hover_ = -1;
    }
    // Farther than a resting hand drifts, and for longer than the single
    // frames where tracking puts it elsewhere.
    constexpr auto kAway = std::chrono::milliseconds(250);
    const float moved =
        stale_hover_ == -2
            ? 0.0f
            : std::hypot(pos_x_ - rest_x_, pos_y_ - rest_y_) / window_height_;
    if (moved <= 0.25f) {
      last_rest_ = now;
    } else if (now - last_rest_ >= kAway) {
      resting_ = false;
    }
    // A resting hand drifts this far now and then, but seldom to stay on
    // another button.
    if (moved <= 0.15f) {
      last_near_rest_ = now;
    } else if (now - last_near_rest_ >= kAway) {
      near_rest_ = false;
    }
    const bool short_move_is_enough =
        start_ == Start::kAfterMove && !hovered_careful_ &&
        (hovered_ < 0 || hovered_ != first_hover_);
    waits_for_move_ = short_move_is_enough ? resting_ && near_rest_ : resting_;
    if (waits_for_move_ ||
        (start_ == Start::kAfterLeaving && stale_hover_ >= 0)) {
      hovered_ = -1;
    }
  }
  constexpr float kHoldSeconds = 1.5f;
  if (hovered_ != held_) {
    held_ = hovered_;
    hold_start_ = now;
  }
  float progress = 0.0f;
  if (held_ >= 0) {
    progress =
        std::chrono::duration<float>(now - hold_start_).count() / kHoldSeconds;
  }
  const ImVec2 pos(pos_x_, pos_y_);
  ImDrawList* draw_list = ImGui::GetForegroundDrawList();
  // White on a dark disc, to be seen on light and dark buttons alike.
  const float thickness = radius * 0.2f;
  draw_list->AddCircleFilled(pos, radius + thickness * 0.5f,
                             IM_COL32(0, 0, 0, 100), 48);
  draw_list->AddCircle(pos, radius, IM_COL32(255, 255, 255, 100), 48,
                       thickness);
  if (progress > 0.0f) {
    draw_list->PathArcTo(pos, radius, -1.5708f,
                         -1.5708f + std::min(progress, 1.0f) * 6.2832f, 48);
    draw_list->PathStroke(IM_COL32_WHITE, thickness);
  }
  draw_list->AddCircleFilled(pos, radius * 0.39f, IM_COL32_WHITE, 24);
  return progress >= 1.0f ? held_ : -1;
}

void MessageBoxDialog::Choose(uint32_t button) {
  chosen_button_ = button;
  ImGui::CloseCurrentPopup();
  Close();
}

// The byte length of the longest prefix of UTF-8 |text| that fits in
// |max_units| UTF-16 code units. A 4-byte character is a surrogate pair.
static size_t FitUtf16Length(std::string_view text, size_t max_units) {
  size_t units = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    const uint8_t byte = uint8_t(text[i]);
    if ((byte & 0xC0) == 0x80) {
      continue;
    }
    const size_t width = byte >= 0xF0 ? 2 : 1;
    if (units + width > max_units) {
      return i;
    }
    units += width;
  }
  return text.size();
}

// Cuts typed or pasted text to the UTF-16 length in UserData.
static int LimitKeyboardText(ImGuiInputTextCallbackData* data) {
  const size_t max_units = *static_cast<const size_t*>(data->UserData);
  const int keep = static_cast<int>(
      FitUtf16Length(std::string_view(data->Buf, data->BufTextLen), max_units));
  if (keep < data->BufTextLen) {
    data->DeleteChars(keep, data->BufTextLen - keep);
  }
  return 0;
}

void KeyboardInputDialog::CopyText(std::string_view text) {
  const size_t length = FitUtf16Length(text, max_chars_);
  std::memcpy(text_buffer_.data(), text.data(), length);
  text_buffer_[length] = '\0';
}

void KeyboardInputDialog::OnDraw(ImGuiIO& io) {
  if (!has_opened_) {
    ImGui::OpenPopup(title_.c_str());
    has_opened_ = true;
  }

  // Center every frame so the window follows resizes.
  ImVec2 center = ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f);
  ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
  // Size constraints leave an auto-resize popup a pixel short of its contents
  ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 30.0f, 0.0f),
                           ImGuiCond_Always);

  // Style like Xbox - white background, black text, Xbox green highlights
  const ImVec4 xbox_green(0.063f, 0.486f, 0.063f, 1.0f);
  ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
  ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.7f, 0.7f, 0.7f, 1.0f));
  ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.0f, 0.0f, 0.0f, 1.0f));
  ImGui::PushStyleColor(ImGuiCol_TitleBg, xbox_green);
  ImGui::PushStyleColor(ImGuiCol_TitleBgActive, xbox_green);
  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.9f, 0.9f, 0.9f, 1.0f));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, xbox_green);
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, xbox_green);
  ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.95f, 0.95f, 0.95f, 1.0f));
  ImGui::PushStyleColor(ImGuiCol_FrameBgHovered,
                        ImVec4(0.9f, 0.9f, 0.9f, 1.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16, 16));

  if (ImGui::BeginPopupModal(title_.c_str(), nullptr,
                             ImGuiWindowFlags_AlwaysAutoResize)) {
    // Handle keyboard escape or gamepad B/Back to cancel
    if (ImGui::IsKeyPressed(ImGuiKey_Escape) || ShouldCloseFromGamepad()) {
      text_ = "";
      cancelled_ = true;
      ImGui::CloseCurrentPopup();
      Close();
    }

    if (description_.size()) {
      ImGui::TextWrapped("%s", description_.c_str());
    }

    ImGui::PushID("input_text");
    // Set focus to InputText on first frame
    if (!focus_set_) {
      ImGui::SetKeyboardFocusHere();
      focus_set_ = true;
    }
    bool input_submitted = ImGui::InputText(
        "##body", text_buffer_.data(), text_buffer_.size(),
        ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackEdit,
        LimitKeyboardText, &max_chars_);
    // Context menu for paste functionality
    if (ImGui::BeginPopupContextItem("input_context_menu")) {
      if (ImGui::MenuItem("Paste")) {
        if (const char* clipboard = ImGui::GetClipboardText()) {
          CopyText(clipboard);
        }
      }
      ImGui::EndPopup();
    }
    ImGui::PopID();

    if (input_submitted) {
      text_ = text_buffer_.data();
      cancelled_ = false;
      ImGui::CloseCurrentPopup();
      Close();
    }

    // OK button
    if (ImGui::Button("OK")) {
      text_ = text_buffer_.data();
      cancelled_ = false;
      ImGui::CloseCurrentPopup();
      Close();
    }
    ImGui::SetItemDefaultFocus();

    ImGui::SameLine();

    // Cancel button
    if (ImGui::Button("Cancel")) {
      text_ = "";
      cancelled_ = true;
      ImGui::CloseCurrentPopup();
      Close();
    }
    ImGui::Spacing();
    ImGui::EndPopup();
  } else {
    Close();
  }

  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor(10);
}

static constexpr char kControllerRequiredTitle[] = "Controller needed";
static constexpr char kControllerRequiredDescription[] =
    "Pick up a controller for this part.";

// kinect: for the Kinect player with the tracking ID, choosing with their
// hand.
static dword_result_t XamShowMessageBoxUi(
    dword_t user_index, lpu16string_t title_ptr, lpu16string_t text_ptr,
    dword_t button_count, lpdword_t button_ptrs, dword_t active_button,
    dword_t flags, pointer_t<MESSAGEBOX_RESULT> result_ptr,
    pointer_t<XAM_OVERLAPPED> overlapped, bool kinect = false,
    uint32_t kinect_tracking_id = 0) {
  std::string title = title_ptr ? xe::to_utf8(title_ptr.value()) : "";
  std::string text = text_ptr ? xe::to_utf8(text_ptr.value()) : "";

  std::vector<std::string> buttons;
  for (uint32_t i = 0; i < button_count; ++i) {
    uint32_t button_ptr = button_ptrs[i];
    auto button = xe::load_and_swap<std::u16string>(
        kernel_state()->memory()->TranslateVirtual(button_ptr));

    if (!button.empty()) {
      buttons.push_back(xe::to_utf8(button));
    }
  }

  if (buttons.empty()) {
    buttons.push_back("OK");
  }

  // The dashboard asks for it when a hand opens a tile that needs a
  // controller. Its value has the passcode modes' bits in it.
  const bool controller_required =
      (flags & XMBox_CONTROLLERREQUIRED) == XMBox_CONTROLLERREQUIRED;
  if (controller_required) {
    title = kControllerRequiredTitle;
    text = kControllerRequiredDescription;
  }

  X_RESULT result;
  switch (flags & 0xF) {
    case XMBox_NOICON: {
    } break;
    case XMBox_ERRORICON: {
    } break;
    case XMBox_WARNINGICON: {
    } break;
    case XMBox_ALERTICON: {
    } break;
  }

  if (kernel_state()->xam_state()->IsUIActive()) {
    return X_ERROR_ACCESS_DENIED;
  }

  kernel_state()->xam_state()->is_xam_dialog_present_.store(true);

  const Emulator* emulator = kernel_state()->emulator();
  xe::ui::ImGuiDrawer* imgui_drawer = emulator->imgui_drawer();
  xe::hid::InputSystem* input_system = emulator->input_system();

  if (!controller_required &&
      (flags & XMBox_PASSCODEMODE || flags & XMBox_VERIFYPASSCODEMODE)) {
    auto close = [result_ptr, active_button](auto* dialog) -> X_RESULT {
      if (dialog->SelectedSignedIn()) {
        // Logged in
        return X_ERROR_SUCCESS;
      } else {
        return X_ERROR_FUNCTION_FAILED;
      }
    };

    result =
        ui::NuiPanelUI::IsUsed()
            ? xeXamDispatchDialog<ui::NuiPasscodeUI>(
                  [&]() {
                    return new ui::NuiPasscodeUI(imgui_drawer, input_system,
                                                 title, text, result_ptr);
                  },
                  close, overlapped)
            : xeXamDispatchDialog<ui::ProfilePasscodeUI>(
                  [&]() {
                    return new ui::ProfilePasscodeUI(imgui_drawer, input_system,
                                                     title, text, result_ptr);
                  },
                  close, overlapped);
  } else {
    auto close = [result_ptr](auto* dialog, uint32_t& extended_error,
                              uint32_t& length) -> X_RESULT {
      length = 0;
      // B fails the request, with no button and the cancel in the extended
      // error.
      if (dialog->cancelled()) {
        result_ptr->ButtonPressed = 0xFFFFFFFF;
        extended_error = X_ERROR_CANCELLED;
        return X_ERROR_FUNCTION_FAILED;
      }
      result_ptr->ButtonPressed = dialog->chosen_button();
      extended_error = X_ERROR_SUCCESS;
      return X_ERROR_SUCCESS;
    };

    result = WithMessageBox([&]<typename Box>() {
      return xeXamDispatchDialogEx<Box>(
          [&]() {
            auto* dialog =
                new Box(imgui_drawer, input_system, title, text, buttons,
                        static_cast<uint32_t>(active_button));
            if (kinect) {
              dialog->EnableKinectCursor(kinect_tracking_id);
            }
            return dialog;
          },
          close, overlapped);
    });
  }

  return result;
}

dword_result_t XamIsUIActive_entry() {
  return kernel_state()->xam_state()->IsUIActive();
}
DECLARE_XAM_EXPORT2(XamIsUIActive, kUI, kImplemented, kHighFrequency);

// https://www.se7ensins.com/forums/threads/working-xshowmessageboxui.844116/
dword_result_t XamShowMessageBoxUI_entry(
    dword_t user_index, lpu16string_t title_ptr, lpu16string_t text_ptr,
    dword_t button_count, lpdword_t button_ptrs, dword_t active_button,
    dword_t flags, pointer_t<MESSAGEBOX_RESULT> result_ptr,
    pointer_t<XAM_OVERLAPPED> overlapped) {
  return XamShowMessageBoxUi(user_index, title_ptr, text_ptr, button_count,
                             button_ptrs, active_button, flags, result_ptr,
                             overlapped);
}
DECLARE_XAM_EXPORT1(XamShowMessageBoxUI, kUI, kImplemented);

dword_result_t XamShowMessageBoxUIEx_entry(
    dword_t user_index, lpu16string_t title_ptr, lpu16string_t text_ptr,
    dword_t button_count, lpdword_t button_ptrs, dword_t active_button,
    dword_t flags, dword_t unknown_unused,
    pointer_t<MESSAGEBOX_RESULT> result_ptr,
    pointer_t<XAM_OVERLAPPED> overlapped) {
  return XamShowMessageBoxUi(user_index, title_ptr, text_ptr, button_count,
                             button_ptrs, active_button, flags, result_ptr,
                             overlapped);
}
DECLARE_XAM_EXPORT1(XamShowMessageBoxUIEx, kUI, kImplemented);

// XamShowMessageBoxUI for a Kinect player, named by their skeleton tracking
// ID (4D530A1A passes 255 as the user index along with it).
dword_result_t XamShowNuiMessageBoxUI_entry(
    dword_t tracking_id, dword_t user_index, lpu16string_t title_ptr,
    lpu16string_t text_ptr, dword_t button_count, lpdword_t button_ptrs,
    dword_t active_button, dword_t flags,
    pointer_t<MESSAGEBOX_RESULT> result_ptr,
    pointer_t<XAM_OVERLAPPED> overlapped) {
  std::string buttons;
  for (uint32_t i = 0; i < button_count; ++i) {
    if (button_ptrs && button_ptrs[i]) {
      buttons += fmt::format(
          "{}\"{}\"", i ? ", " : "",
          xe::to_utf8(xe::load_and_swap<std::u16string>(
              kernel_state()->memory()->TranslateVirtual(button_ptrs[i]))));
    }
  }
  XELOGI("XamShowNuiMessageBoxUI({:08X}, {}): {} [{}], flags {:X}",
         uint32_t(tracking_id), uint32_t(user_index),
         text_ptr ? xe::to_utf8(text_ptr.value()) : std::string(), buttons,
         uint32_t(flags));
  auto result = kernel_state()->nui()->NuiHudCheck(tracking_id);
  if (result) {
    return result;
  }
  return XamShowMessageBoxUi(user_index, title_ptr, text_ptr, button_count,
                             button_ptrs, active_button, flags | 0x2000,
                             result_ptr, overlapped, true, tracking_id);
}
DECLARE_XAM_EXPORT1(XamShowNuiMessageBoxUI, kUI, kSketchy);

dword_result_t XNotifyQueueUI_entry(dword_t exnq, dword_t dwUserIndex,
                                    qword_t qwAreas,
                                    lpu16string_t displayText_ptr,
                                    lpvoid_t contextData) {
  std::string displayText = "";
  const uint8_t position_id = static_cast<uint8_t>(qwAreas);

  if (displayText_ptr) {
    displayText = xe::to_utf8(displayText_ptr.value());
  }

  XELOGI("XNotifyQueueUI: {}", displayText);

  const Emulator* emulator = kernel_state()->emulator();
  xe::ui::ImGuiDrawer* imgui_drawer = emulator->imgui_drawer();
  const uint8_t user_index = static_cast<uint8_t>(dwUserIndex);

  // Notifications register with the drawer when constructed.
  emulator->display_window()->app_context().CallInUIThread(
      [imgui_drawer, displayText, user_index, position_id]() {
        new xe::ui::XNotifyWindow(imgui_drawer, "", displayText, user_index,
                                  position_id);
      });

  // XNotifyQueueUI -> XNotifyQueueUIEx -> XMsgProcessRequest ->
  // XMsgStartIORequestEx & XMsgInProcessCall
  return X_ERROR_SUCCESS;
}
DECLARE_XAM_EXPORT1(XNotifyQueueUI, kUI, kSketchy);

// https://www.se7ensins.com/forums/threads/release-how-to-use-xshowkeyboardui-release.906568/
dword_result_t XamShowKeyboardUI_entry(
    dword_t user_index, dword_t flags, lpu16string_t default_text,
    lpu16string_t title, lpu16string_t description, lpu16string_t buffer,
    dword_t buffer_length, pointer_t<XAM_OVERLAPPED> overlapped) {
  if (!buffer) {
    return X_ERROR_INVALID_PARAMETER;
  }

  assert_not_null(overlapped);

  // For either of the two boxes below.
  auto close = [buffer, buffer_length](auto* dialog, uint32_t& extended_error,
                                       uint32_t& length) -> X_RESULT {
    if (dialog->cancelled()) {
      extended_error = X_ERROR_CANCELLED;
      length = 0;
      return X_ERROR_SUCCESS;
    } else {
      // Zero the output buffer.
      auto text = xe::to_utf16(dialog->text());
      string_util::copy_and_swap_truncating(buffer, text, buffer_length);
      extended_error = X_ERROR_SUCCESS;
      length = 0;
      return X_ERROR_SUCCESS;
    }
  };

  if (kernel_state()->xam_state()->IsUIActive()) {
    return X_ERROR_ACCESS_DENIED;
  }

  kernel_state()->xam_state()->is_xam_dialog_present_.store(true);

  const Emulator* emulator = kernel_state()->emulator();
  xe::ui::ImGuiDrawer* imgui_drawer = emulator->imgui_drawer();
  xe::hid::InputSystem* input_system = emulator->input_system();

  std::string title_str = title ? xe::to_utf8_lossy(title.value()) : "";
  std::string desc_str =
      description ? xe::to_utf8_lossy(description.value()) : "";
  std::string def_text_str =
      default_text ? xe::to_utf8_lossy(default_text.value()) : "";

  // If no default text provided, use the user's gamertag
  if (def_text_str.empty()) {
    auto profile_manager = kernel_state()->xam_state()->profile_manager();
    if (profile_manager) {
      // Try the specified user_index first, fall back to slot 0
      auto profile =
          profile_manager->GetProfile(static_cast<uint8_t>(user_index));
      if (!profile) {
        profile = profile_manager->GetProfile(static_cast<uint8_t>(0));
      }
      if (profile) {
        def_text_str = profile->name();
      }
    }
  }

  if (ui::NuiKeyboardUI::IsUsed()) {
    // What the console's keyboard makes of the flags, which it gets as they
    // are: xam.xex 0x816C1F38, vk.xex 0x917D9600 (17559).
    constexpr uint32_t kHighlightText = 0x20000000;
    constexpr uint32_t kStartOnDone = 0x10000000;
    constexpr uint32_t kLayoutMask = 0x87FFFFFF;
    constexpr uint32_t kPasswordLayout = 0x80;
    return xeXamDispatchDialogEx<ui::NuiKeyboardUI>(
        [&]() {
          return new ui::NuiKeyboardUI(
              imgui_drawer, input_system,
              {.title = title_str,
               .description = desc_str,
               .text = def_text_str,
               .max_units = buffer_length ? buffer_length - 1 : 0u,
               .highlighted = (flags & kHighlightText) != 0,
               .start_on_done = (flags & kStartOnDone) != 0,
               .hidden = (flags & kLayoutMask) == kPasswordLayout});
        },
        close, overlapped);
  }
  return xeXamDispatchDialogEx<KeyboardInputDialog>(
      [&]() {
        return new KeyboardInputDialog(imgui_drawer, input_system, title_str,
                                       desc_str, def_text_str, buffer_length);
      },
      close, overlapped);
}
DECLARE_XAM_EXPORT1(XamShowKeyboardUI, kUI, kImplemented);

// kinect_player: the tracking ID of the Kinect player whose hand can choose.
static dword_result_t XamShowDeviceSelectorUi(
    dword_t user_index, dword_t content_flags, lpdword_t device_id_ptr,
    pointer_t<XAM_OVERLAPPED> overlapped,
    std::optional<uint32_t> kinect_player = std::nullopt) {
  if (!overlapped) {
    return X_ERROR_INVALID_PARAMETER;
  }

  if ((user_index >= XUserMaxUserCount && user_index != XUserIndexAny) ||
      (content_flags & 0x83F00008) != 0 || !device_id_ptr) {
    XOverlappedSetExtendedError(overlapped, X_ERROR_INVALID_PARAMETER);
    return X_ERROR_INVALID_PARAMETER;
  }

  std::vector<const DummyDeviceInfo*> devices = ListStorageDevices();

  if (!cvars::storage_selection_dialog) {
    // Default to the first storage device (HDD).
    return xeXamDispatchWithoutDialog(
        [device_id_ptr, devices]() -> X_RESULT {
          if (devices.empty()) {
            return X_ERROR_CANCELLED;
          }

          const DummyDeviceInfo* device_info = devices.front();
          *device_id_ptr = static_cast<uint32_t>(device_info->device_id);
          return X_ERROR_SUCCESS;
        },
        overlapped);
  }

  auto close = [device_id_ptr, devices](auto* dialog) -> X_RESULT {
    uint32_t button = dialog->chosen_button();
    if (dialog->cancelled() || button >= devices.size()) {
      return X_ERROR_CANCELLED;
    }

    const DummyDeviceInfo* device_info = devices.at(button);
    *device_id_ptr = static_cast<uint32_t>(device_info->device_id);
    return X_ERROR_SUCCESS;
  };

  if (kernel_state()->xam_state()->IsUIActive()) {
    return X_ERROR_ACCESS_DENIED;
  }

  kernel_state()->xam_state()->is_xam_dialog_present_.store(true);

  std::string title = "Select storage device";
  std::string desc = "";

  cxxopts::OptionNames buttons;
  for (auto& device_info : devices) {
    buttons.push_back(to_utf8(device_info->name));
  }
  buttons.push_back("Cancel");

  const Emulator* emulator = kernel_state()->emulator();
  xe::ui::ImGuiDrawer* imgui_drawer = emulator->imgui_drawer();
  xe::hid::InputSystem* input_system = emulator->input_system();
  return ShowMessageBox(imgui_drawer, input_system, title, desc, buttons,
                        kinect_player, close, overlapped);
}

dword_result_t XamShowDeviceSelectorUI_entry(
    dword_t user_index, dword_t content_type, dword_t content_flags,
    qword_t total_requested, lpdword_t device_id_ptr,
    pointer_t<XAM_OVERLAPPED> overlapped) {
  return XamShowDeviceSelectorUi(user_index, content_flags, device_id_ptr,
                                 overlapped);
}
DECLARE_XAM_EXPORT1(XamShowDeviceSelectorUI, kUI, kImplemented);

// XamShowDeviceSelectorUI for a Kinect player, named by their skeleton tracking
// ID. Kinect titles pick where they save with it.
dword_result_t XamShowNuiDeviceSelectorUI_entry(
    dword_t tracking_id, dword_t user_index, dword_t content_type,
    dword_t content_flags, qword_t total_requested, lpdword_t device_id_ptr,
    pointer_t<XAM_OVERLAPPED> overlapped) {
  XELOGI("XamShowNuiDeviceSelectorUI({:08X}, {}, {:08X}, {:08X}, {})",
         uint32_t(tracking_id), uint32_t(user_index), uint32_t(content_type),
         uint32_t(content_flags), uint64_t(total_requested));
  auto result = kernel_state()->nui()->NuiHudCheck(tracking_id);
  if (result) {
    return result;
  }
  return XamShowDeviceSelectorUi(user_index, content_flags, device_id_ptr,
                                 overlapped, uint32_t(tracking_id));
}
DECLARE_XAM_EXPORT1(XamShowNuiDeviceSelectorUI, kUI, kSketchy);

const char kDiscReadErrorTitle[] = "Disc Read Error";
const char kDiscReadErrorDescription[] =
    "There's been an issue reading content from the game disc.\nThis is "
    "likely caused by bad or unimplemented file IO calls.";

// Waits until the player closes it. kinect_player: whose hand can.
static void ShowDirtyDiscError(
    const char* kinect_text,
    std::optional<uint32_t> kinect_player = std::nullopt) {
  const Emulator* emulator = kernel_state()->emulator();
  ShowMessageBox(
      emulator->imgui_drawer(), emulator->input_system(), kDiscReadErrorTitle,
      ui::NuiMessageBoxUI::IsUsed() ? kinect_text : kDiscReadErrorDescription,
      {"OK"}, kinect_player, [](auto*) -> X_RESULT { return X_ERROR_SUCCESS; },
      0);
}

void XamShowDirtyDiscErrorUI_entry(dword_t user_index,
                                   const ppc_context_t& context) {
  XELOGE("XamShowDirtyDiscErrorUI: title reported a disc read error, lr {:08X}",
         uint32_t(context->lr));

  ShowDirtyDiscError("The game couldn't read its files. It will close now.");
  // Does not return.
  kernel_state()->ExitToDashboard();
}
DECLARE_XAM_EXPORT1(XamShowDirtyDiscErrorUI, kUI, kImplemented);

dword_result_t XamShowNuiDirtyDiscErrorUI_entry(dword_t tracking_id) {
  auto result = kernel_state()->nui()->NuiHudCheck(tracking_id);
  if (result) {
    return result;
  }
  // XamShowAndWaitForMessageBoxEx, same as XamShowDirtyDiscErrorUI except flag
  // = 0x2001, user index always set to XUserIndexAny
  ShowDirtyDiscError("The game couldn't read its files.",
                     uint32_t(tracking_id));
  return X_ERROR_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamShowNuiDirtyDiscErrorUI, kUI, kStub);

// Tells a Kinect player to pick up a controller, as xam 17559 does
// (0x816C21C8): the system's Kinect check, then a message box that waits for
// the player to close it. While another system screen is up, xam's box tries
// again every millisecond until it can show (0x816E0F60), so the title waits.
dword_result_t XamShowNuiControllerRequiredUI_entry(dword_t tracking_id) {
  auto result = kernel_state()->nui()->NuiHudCheck(tracking_id);
  XELOGI("XamShowNuiControllerRequiredUI({:08X}): {:X}", uint32_t(tracking_id),
         result);
  if (result) {
    return result;
  }
  while (kernel_state()->xam_state()->is_xam_dialog_present_.exchange(true)) {
    GuestScheduler::SpinYield(std::chrono::milliseconds(1));
  }
  const Emulator* emulator = kernel_state()->emulator();
  return ShowMessageBox(
      emulator->imgui_drawer(), emulator->input_system(),
      kControllerRequiredTitle, kControllerRequiredDescription, {"OK"},
      uint32_t(tracking_id), [](auto*) -> X_RESULT { return X_ERROR_SUCCESS; },
      0);
}
DECLARE_XAM_EXPORT1(XamShowNuiControllerRequiredUI, kUI, kImplemented);

static constexpr char kKinectMissingTitle[] = "Kinect isn't connected";
static constexpr char kKinectMissingDescription[] =
    "Check the sensor's cable and power.";

// On a console the Troubleshooter is a system app the title goes on under,
// told by the system UI notifications. Not shown while another screen is up.
void ShowNuiSensorTroubleshooter() {
  auto* xam = kernel_state()->xam_state();
  const Emulator* emulator = kernel_state()->emulator();
  if (!emulator->display_window() || !emulator->imgui_drawer() ||
      xam->is_xam_dialog_present_.exchange(true)) {
    return;
  }
  XELOGI("Kinect: the sensor isn't ready, showing the Kinect Troubleshooter");
  kernel_state()->BroadcastNotification(kXNotificationSystemUI, true);
  auto closed = [](auto*) {
    std::jthread t([] {
      xe::threading::Sleep(kUIDelayMillis);
      kernel_state()->xam_state()->is_xam_dialog_present_.store(false);
      kernel_state()->BroadcastNotification(kXNotificationSystemUI, false);
    });
    t.detach();
  };
  if (!WithMessageBox([&]<typename Box>() {
        return xeXamShowDialog<Box>(
            [&]() {
              return new Box(emulator->imgui_drawer(), emulator->input_system(),
                             kKinectMissingTitle, kKinectMissingDescription,
                             {"OK"}, 0);
            },
            closed);
      })) {
    xam->is_xam_dialog_present_.store(false);
    kernel_state()->BroadcastNotification(kXNotificationSystemUI, false);
  }
}

dword_result_t XamShowPartyUI_entry(dword_t user_index) {
  return X_ERROR_FUNCTION_FAILED;
}
DECLARE_XAM_EXPORT1(XamShowPartyUI, kUI, kStub);

dword_result_t XamShowCommunitySessionsUI_entry(dword_t user_index,
                                                dword_t social_sessions_flags) {
  return X_ERROR_FUNCTION_FAILED;
}
DECLARE_XAM_EXPORT1(XamShowCommunitySessionsUI, kUI, kStub);

static constexpr char kMarketplaceUnavailable[] =
    "The store isn't available. Content you have as a file can be added from "
    "the File menu, with Install Content.";

// https://gitlab.com/GlitchyScripts/xlivelessness/-/blob/master/xlivelessness/xlive/xdefs.hpp?ref_type=heads#L1235
//
// kinect_player: the tracking ID of the Kinect player whose hand can choose.
static dword_result_t XamShowMarketplaceUi(
    dword_t user_index, dword_t ui_type, qword_t offer_id,
    std::optional<uint32_t> kinect_player = std::nullopt) {
  // ui_type:
  // 0 - view all content for the current title
  // 1 - view content specified by offer id
  // offer_types:
  // filter for content list, usually just -1
  // content_category:
  // filter on item types for games (e.g. cars, maps, weapons, etc)
  if (user_index >= XUserMaxUserCount || ui_type >= MaxEntrypoint) {
    return X_ERROR_INVALID_PARAMETER;
  }

  if (!kernel_state()->xam_state()->IsUserSignedIn(user_index)) {
    return X_ERROR_NO_SUCH_USER;
  }

  if (kernel_state()->xam_state()->IsUIActive()) {
    return X_ERROR_ACCESS_DENIED;
  }

  kernel_state()->xam_state()->is_xam_dialog_present_.store(true);

  bool is_xbla_unlock_offer =
      (offer_id == ((uint64_t(kernel_state()->title_id()) << 32) | 1ull));

  auto close = [ui_type, is_xbla_unlock_offer](auto* dialog) -> void {
    if (ui_type == 1 && is_xbla_unlock_offer && !dialog->cancelled()) {
      uint32_t button = dialog->chosen_button();
      if (button == 0) {
        cvars::license_mask = 1;

        kernel_state()->BroadcastNotification(
            kXNotificationLiveContentInstalled, 0);
      }
    }
  };

  std::string title = "Xbox Marketplace";
  std::string desc = "";
  cxxopts::OptionNames buttons;

  switch (ui_type) {
    case X_MARKETPLACE_ENTRYPOINT::ContentList:
      desc =
          "Game requested to open marketplace page with all content for the "
          "current title ID.";
      break;
    case X_MARKETPLACE_ENTRYPOINT::ContentItem:
      desc = fmt::format(
          "Game requested to open marketplace page for offer ID 0x{:016X}.",
          static_cast<uint64_t>(offer_id));
      break;
    case X_MARKETPLACE_ENTRYPOINT::MembershipList:
      desc =
          "Game requested to open marketplace page with all Xbox Live "
          "memberships.";
      break;
    case X_MARKETPLACE_ENTRYPOINT::MembershipItem:
      desc = fmt::format(
          "Game requested to open marketplace page for an Xbox Live "
          "membership offer 0x{:016X}.",
          static_cast<uint64_t>(offer_id));
      break;
    case X_MARKETPLACE_ENTRYPOINT::ContentList_Background:
      // Used when accessing microsoft points
      desc = fmt::format(
          "Xbox Marketplace requested access to Microsoft Points offer page "
          "0x{:016X}.",
          static_cast<uint64_t>(offer_id));
      break;
    case X_MARKETPLACE_ENTRYPOINT::ContentItem_Background:
      // Used when accessing credit card information and calls
      // XamShowCreditCardUI
      desc = fmt::format(
          "Xbox Marketplace requested access to credit card information page "
          "0x{:016X}.",
          static_cast<uint64_t>(offer_id));
      break;
    case X_MARKETPLACE_ENTRYPOINT::ForcedNameChangeV1:
      // Used by XamShowForcedNameChangeUI v1888
      desc = fmt::format("Changing gamertag currently not implemented.");
      break;
    case X_MARKETPLACE_ENTRYPOINT::ForcedNameChangeV2:
      // Used by XamShowForcedNameChangeUI NXE and up
      desc = fmt::format("Changing gamertag currently not implemented.");
      break;
    case X_MARKETPLACE_ENTRYPOINT::GamerTagPurchase:
      // Used by dashboard when selecting change gamertag in profile menu
      desc = fmt::format("Changing gamertag currently not implemented.");
      break;
    case X_MARKETPLACE_ENTRYPOINT::ActiveDownloads:
      // Used in profile tabs when clicking active downloads
      desc = fmt::format(
          "There are no current plans to download files from Xbox "
          "Marketplace.");
      break;
    default:
      desc = fmt::format("Unknown marketplace op {:d}",
                         static_cast<uint32_t>(ui_type));
      break;
  }

  desc +=
      "\nNote that since Xenia cannot access Xbox Marketplace, any DLC must be "
      "installed manually using File -> Install Content.";

  const bool kinect = ui::NuiMessageBoxUI::IsUsed();
  if (kinect) {
    // What it means to the player, without the names of the requests.
    switch (ui_type) {
      case X_MARKETPLACE_ENTRYPOINT::ForcedNameChangeV1:
      case X_MARKETPLACE_ENTRYPOINT::ForcedNameChangeV2:
      case X_MARKETPLACE_ENTRYPOINT::GamerTagPurchase:
        desc =
            "Your gamertag can't be changed here. On the dashboard, open "
            "Settings and then Profile.";
        break;
      default:
        desc = kMarketplaceUnavailable;
        break;
    }
  }

  switch (ui_type) {
    case X_MARKETPLACE_ENTRYPOINT::ContentList:
    default:
      buttons.push_back("OK");
      break;
    case X_MARKETPLACE_ENTRYPOINT::ContentItem:
      if (is_xbla_unlock_offer) {
        if (kinect) {
          desc =
              "The store isn't available. Should this game run in full mode "
              "until the emulator is closed?";
        } else {
          desc +=
              "\n\nTo start trial games in full mode, set license_mask to 1 in "
              "Xenia config file.\n\nDo you wish to change license_mask to 1 "
              "for *this session*?";
        }
        buttons.push_back("Yes");
        buttons.push_back("No");
      } else {
        buttons.push_back("OK");
      }
      break;
  }

  const Emulator* emulator = kernel_state()->emulator();
  xe::ui::ImGuiDrawer* imgui_drawer = emulator->imgui_drawer();
  xe::hid::InputSystem* input_system = emulator->input_system();
  return WithMessageBox([&]<typename Box>() {
    return xeXamDispatchDialogAsync<Box>(
        [&]() {
          auto* dialog =
              new Box(imgui_drawer, input_system, title, desc, buttons, 0);
          if (kinect_player) {
            dialog->EnableKinectCursor(*kinect_player);
          }
          return dialog;
        },
        close);
  });
}

dword_result_t XamShowMarketplaceUIEx_entry(dword_t user_index, dword_t ui_type,
                                            qword_t offer_id,
                                            dword_t offer_type,
                                            dword_t content_category,
                                            unknown_t unk6, unknown_t unk7,
                                            dword_t title_id) {
  return XamShowMarketplaceUi(user_index, ui_type, offer_id);
}
DECLARE_XAM_EXPORT1(XamShowMarketplaceUIEx, kUI, kSketchy);

dword_result_t XamShowMarketplaceUI_entry(dword_t user_index, dword_t ui_type,
                                          qword_t offer_id, dword_t offer_type,
                                          dword_t content_category,
                                          dword_t title_id) {
  return XamShowMarketplaceUIEx_entry(user_index, ui_type, offer_id, offer_type,
                                      content_category, 0, 0, title_id);
}
DECLARE_XAM_EXPORT1(XamShowMarketplaceUI, kUI, kSketchy);

dword_result_t XamShowNuiMarketplaceUI_entry(
    dword_t tracking_id, dword_t user_index, dword_t ui_type, qword_t offer_id,
    dword_t offer_type, dword_t content_category, dword_t title_id) {
  return XamShowMarketplaceUi(user_index, ui_type, offer_id,
                              uint32_t(tracking_id));
}
DECLARE_XAM_EXPORT1(XamShowNuiMarketplaceUI, kUI, kSketchy);

dword_result_t XamShowMarketplaceDownloadItemsUI_entry(
    dword_t user_index, dword_t ui_type, lpqword_t offers, dword_t num_offers,
    lpdword_t hresult_ptr, pointer_t<XAM_OVERLAPPED> overlapped) {
  if (user_index >= XUserMaxUserCount || !offers || num_offers > 6) {
    return X_ERROR_INVALID_PARAMETER;
  }

  if (!kernel_state()->xam_state()->IsUserSignedIn(user_index)) {
    if (overlapped) {
      kernel_state()->CompleteOverlappedImmediate(overlapped,
                                                  X_ERROR_NO_SUCH_USER);
      return X_ERROR_IO_PENDING;
    }
    return X_ERROR_NO_SUCH_USER;
  }

  if (kernel_state()->xam_state()->IsUIActive()) {
    return X_ERROR_ACCESS_DENIED;
  }

  kernel_state()->xam_state()->is_xam_dialog_present_.store(true);

  auto close = [hresult_ptr](auto* dialog) -> X_RESULT {
    if (hresult_ptr) {
      // TODO
      *hresult_ptr = X_E_SUCCESS;
    }
    return X_ERROR_SUCCESS;
  };

  std::string title = "Xbox Marketplace";
  std::string desc = "";
  cxxopts::OptionNames buttons = {"OK"};

  switch (ui_type) {
    case X_MARKETPLACE_DOWNLOAD_ITEMS_ENTRYPOINTS::FREEITEMS:
      desc =
          "Game requested to open download page for the following free offer "
          "IDs:";
      break;
    case X_MARKETPLACE_DOWNLOAD_ITEMS_ENTRYPOINTS::PAIDITEMS:
      desc =
          "Game requested to open download page for the following offer IDs:";
      break;
    default:
      return X_ERROR_INVALID_PARAMETER;
  }

  for (uint32_t i = 0; i < num_offers; i++) {
    desc += fmt::format("\n0x{:16X}", offers[i].get());
  }

  desc +=
      "\n\nNote that since Xenia cannot access Xbox Marketplace, any DLC "
      "must "
      "be installed manually using File -> Install Content.";
  if (ui::NuiMessageBoxUI::IsUsed()) {
    desc = kMarketplaceUnavailable;
  }

  const Emulator* emulator = kernel_state()->emulator();
  xe::ui::ImGuiDrawer* imgui_drawer = emulator->imgui_drawer();
  xe::hid::InputSystem* input_system = emulator->input_system();
  return ShowMessageBox(imgui_drawer, input_system, title, desc, buttons,
                        std::nullopt, close, overlapped);
}
DECLARE_XAM_EXPORT1(XamShowMarketplaceDownloadItemsUI, kUI, kSketchy);

// Largest order the purchase UI accepts and the receipt buffer size it asks
// for when queried.
constexpr uint32_t kMarketplaceOrderMaxSize = 0x13880;

// Without a receipt buffer it only reports the size it needs. A purchase needs
// a signed in user and no other system UI, then goes to the marketplace guide,
// the Kinect one for a nonzero tracking_id. There is no marketplace here, so
// the order is taken as cancelled. What the guide reports without LIVE isn't
// known. Returns an HRESULT.
dword_result_t XamShowMarketplacePurchaseOrderUIEx_entry(
    dword_t user_index, dword_t tracking_id, dword_t order_size, lpvoid_t order,
    lpdword_t receipt_size_ptr, lpvoid_t receipt, dword_t unknown,
    pointer_t<XAM_OVERLAPPED> overlapped) {
  if (!receipt && receipt_size_ptr) {
    *receipt_size_ptr = kMarketplaceOrderMaxSize;
    return X_E_SUCCESS;
  }
  if (user_index >= XUserMaxUserCount || !order || !receipt ||
      !receipt_size_ptr || order_size > kMarketplaceOrderMaxSize ||
      receipt_size_ptr.value() < kMarketplaceOrderMaxSize) {
    return X_E_INVALIDARG;
  }
  if (!kernel_state()->xam_state()->GetUserProfile(user_index)) {
    return X_E_NO_SUCH_USER;
  }
  if (kernel_state()->xam_state()->IsUIActive()) {
    return X_E_ACCESS_DENIED;
  }
  XELOGI(
      "XamShowMarketplacePurchaseOrderUIEx: no Xbox LIVE Marketplace, "
      "cancelling the order");
  const X_RESULT result = xeXamDispatchWithoutDialog(
      []() { return X_ERROR_CANCELLED; }, overlapped.guest_address());
  return X_HRESULT_FROM_WIN32(result);
}
DECLARE_XAM_EXPORT1(XamShowMarketplacePurchaseOrderUIEx, kUI, kSketchy);

// Tells the user an optional media update is needed, with a message box that
// offers the marketplace to a LIVE profile. user_index may be XUserIndexAny. A
// bad one fails the request rather than the call. With no message box here
// the request succeeds as if it were dismissed. The call returns 0, queued or
// not.
dword_result_t XamShowOptionalMediaUpdateRequiredUI_entry(
    dword_t user_index, pointer_t<XAM_OVERLAPPED> overlapped) {
  if (user_index >= XUserMaxUserCount && user_index != XUserIndexAny) {
    if (overlapped) {
      kernel_state()->CompleteOverlappedImmediateEx(overlapped.guest_address(),
                                                    X_ERROR_FUNCTION_FAILED,
                                                    X_E_INVALIDARG, 0);
    } else {
      XThread::SetLastError(X_E_INVALIDARG);
    }
    return X_ERROR_SUCCESS;
  }
  XELOGI("XamShowOptionalMediaUpdateRequiredUI: no message box to show");
  xeXamDispatchWithoutDialog([]() { return X_ERROR_SUCCESS; },
                             overlapped.guest_address());
  return X_ERROR_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamShowOptionalMediaUpdateRequiredUI, kUI, kSketchy);

dword_result_t XamShowGoldUpgradeUI_entry(dword_t user_index, dword_t unk,
                                          dword_t title_id) {
  return X_ERROR_FUNCTION_FAILED;
}
DECLARE_XAM_EXPORT1(XamShowGoldUpgradeUI, kUI, kStub);

dword_result_t XamShowMultiplayerUpgradeUI_entry(dword_t user_index) {
  return XamShowGoldUpgradeUI_entry(user_index, 6,
                                    kernel_state()->emulator()->title_id());
}
DECLARE_XAM_EXPORT1(XamShowMultiplayerUpgradeUI, kUI, kImplemented);

dword_result_t XamShowForcedNameChangeUI_entry(dword_t user_index) {
  return XamShowMarketplaceUIEx_entry(
      user_index, X_MARKETPLACE_ENTRYPOINT::ForcedNameChangeV2, 0, 0xffffffff,
      0, 0, 0, 0);
}
DECLARE_XAM_EXPORT1(XamShowForcedNameChangeUI, kUI, kImplemented);

bool xeDrawProfileContent(xe::ui::ImGuiDrawer* imgui_drawer,
                          const uint64_t xuid, const uint8_t user_index,
                          const X_XAMACCOUNTINFO* account,
                          const xe::ui::ImmediateTexture* profile_icon,
                          std::function<bool()> context_menu,
                          std::function<void()> on_profile_change,
                          uint64_t* selected_xuid) {
  const ImVec2 start_position = ImGui::GetCursorPos();

  // Width 0 fills the row without widening the window, which then fits the
  // icon and text.
  const float text_height = ImGui::GetTextLineHeight() * 3;  // 3 lines of text
  const ImVec2 content_size =
      ImVec2(0.0f, std::max(xe::ui::default_image_icon_size.y, text_height));

  // Draw selectable first as background
  bool clicked = false;
  if (xuid && selected_xuid) {
    if (ImGui::Selectable("##Selectable", *selected_xuid == xuid,
                          ImGuiSelectableFlags_SpanAllColumns |
                              ImGuiSelectableFlags_AllowOverlap,
                          content_size)) {
      *selected_xuid = xuid;
      clicked = true;
    }
    // Update selection when focus moves to this item
    if (ImGui::IsItemFocused()) {
      *selected_xuid = xuid;
    }
    // Reset cursor to draw content on top
    ImGui::SetCursorPos(start_position);
  }

  // Draw content on top of selectable
  ImGui::BeginGroup();
  {
    if (profile_icon) {
      ImGui::Image(reinterpret_cast<ImTextureID>(profile_icon),
                   xe::ui::default_image_icon_size);
    } else {
      if (user_index < XUserMaxUserCount) {
        const auto icon = imgui_drawer->GetNotificationIcon(user_index);
        ImGui::Image(reinterpret_cast<ImTextureID>(icon),
                     xe::ui::default_image_icon_size);
      } else {
        ImGui::Dummy(xe::ui::default_image_icon_size);
      }
    }

    ImGui::SameLine();

    ImGui::BeginGroup();
    {
      ImGui::TextUnformatted(
          fmt::format("User: {}\n", account->GetGamertagString()).c_str());
      ImGui::TextUnformatted(fmt::format("XUID: {:016X}  \n", xuid).c_str());
      if (user_index != XUserIndexAny) {
        ImGui::TextUnformatted(
            fmt::format("Assigned to slot: {}\n", user_index + 1).c_str());
      } else {
        ImGui::TextUnformatted(fmt::format("Profile is not signed in").c_str());
      }
    }
    ImGui::EndGroup();
  }
  ImGui::EndGroup();

  if (clicked) {
    ImGui::OpenPopup("Profile Menu");
  }

  if (context_menu) {
    return context_menu();
  }

  return true;
}

// For kinect_first_player_signed_in. Once in a run of the emulator, as nobody
// holds a Kinect ID slot when it starts: kept outside the kernel state, which
// is made anew for every title.
namespace {
constexpr uint32_t kNuiFirstUser = 0;
struct NuiFirstPlayer {
  std::mutex mutex;
  // Whether nobody is given it any more: someone has the profile, or the title
  // has refused too often.
  bool settled = false;
  uint32_t refusals = 0;
  // Whether the profile is held by who was given it unasked.
  bool given = false;
  uint32_t tracking_id = 0;
  std::chrono::steady_clock::time_point given_at;
};
NuiFirstPlayer nui_first_player;
}  // namespace

// Whether someone given the profile unasked signs in as who they really are:
// the profile is to let go of their slot, for its owner to be asked for.
static bool IsNuiFirstPlayerSomeoneElse(uint32_t tracking_id,
                                        uint32_t user_index) {
  auto* identity = kernel_state()->nui_identity();
  {
    std::lock_guard<std::mutex> lock(nui_first_player.mutex);
    uint32_t known_as = XUserIndexAny;
    if (!nui_first_player.given || user_index == kNuiFirstUser ||
        (tracking_id != nui_first_player.tracking_id &&
         (!identity->GetPlayerUserIndex(tracking_id, known_as) ||
          known_as != kNuiFirstUser))) {
      return false;
    }
    nui_first_player.given = false;
  }
  XELOGI("Kinect sign-in: the first player is someone else after all");
  return true;
}

// Signs the player in as the first user without the sign-in screen, if they are
// the first the title asks about. The title sees the system's screen come and
// go. False if they are to be asked.
static bool SignInNuiFirstPlayer(uint32_t tracking_id, uint32_t user_index) {
  if (!cvars::kinect_first_player_signed_in || !tracking_id ||
      (user_index != XUserIndexAny && user_index != kNuiFirstUser)) {
    return false;
  }
  auto* xam_state = kernel_state()->xam_state();
  const uint32_t faces_saved = kernel_state()->nui_identity()->faces_saved();
  bool enroll = true;
  {
    std::lock_guard<std::mutex> lock(nui_first_player.mutex);
    uint32_t slot;
    if (nui_first_player.settled) {
      // Titles ask twice within a second or so, the second time with the screen
      // of the first still up on a console.
      constexpr auto kAskedAgain = std::chrono::seconds(5);
      if (!nui_first_player.given ||
          tracking_id != nui_first_player.tracking_id ||
          std::chrono::steady_clock::now() - nui_first_player.given_at >
              kAskedAgain) {
        return false;
      }
      enroll = false;
    } else if (!xam_state->IsUserSignedIn(kNuiFirstUser)) {
      return false;
    } else if (kernel_state()->nui_identity()->GetSlot(kNuiFirstUser, slot)) {
      // Known by their saved face, so whoever is asked about is someone else.
      nui_first_player.settled = true;
      return false;
    }
    nui_first_player.settled = true;
    nui_first_player.given = true;
    nui_first_player.tracking_id = tracking_id;
    nui_first_player.given_at = std::chrono::steady_clock::now();
  }
  XELOGI("Kinect sign-in: tracking ID {:X} is the first player{}", tracking_id,
         enroll ? ", signed in without asking" : ", asked about again");
  xam_state->is_kinect_signin_present_.store(true);
  xam_state->is_xam_dialog_present_.store(true);
  kernel_state()->BroadcastNotification(kXNotificationSystemUI, true);
  std::thread([enroll, tracking_id, faces_saved]() {
    if (enroll) {
      auto* identity = kernel_state()->nui_identity();
      if (!identity->SignInOnceLearned(tracking_id, kNuiFirstUser,
                                       faces_saved)) {
        // For the next title to ask about them.
        std::lock_guard<std::mutex> lock(nui_first_player.mutex);
        nui_first_player.settled = false;
        nui_first_player.given = false;
        return;
      }
      uint32_t slot;
      std::lock_guard<std::mutex> lock(nui_first_player.mutex);
      if (identity->GetSlot(kNuiFirstUser, slot)) {
        nui_first_player.given_at = std::chrono::steady_clock::now();
      } else {
        // Still learning, or out of view. The title asks again, and gets the
        // same answer twice more. Then the sign-in screen.
        constexpr uint32_t kMaxRefusals = 3;
        XELOGW("Kinect sign-in: the title didn't take the first player");
        nui_first_player.given = false;
        nui_first_player.settled = ++nui_first_player.refusals >= kMaxRefusals;
      }
    }
    xe::threading::Sleep(kUIDelayMillis);
    kernel_state()->xam_state()->is_xam_dialog_present_.store(false);
    kernel_state()->xam_state()->is_kinect_signin_present_.store(false);
    kernel_state()->BroadcastNotification(kXNotificationSystemUI, false);
  }).detach();
  return true;
}

// A Kinect player has signed in with the Kinect sign-in: they are the profile
// once their Kinect ID slot is, which the title looks for as the sign-in
// closes. FinishNuiSignin is for after the dialog, on a thread that may wait.
static void RequestNuiSignin(uint32_t tracking_id, ui::NuiSigninUI* dialog) {
  const uint32_t user_index = dialog->signed_in_user();
  if (user_index != XUserIndexAny) {
    kernel_state()->nui_identity()->RequestSignIn(
        tracking_id, user_index,
        IsNuiFirstPlayerSomeoneElse(tracking_id, user_index) ? kNuiFirstUser
                                                             : XUserIndexAny);
  }
}
static void FinishNuiSignin() { kernel_state()->nui_identity()->RunSignIn(); }

// kinect: for the Kinect player with the tracking ID.
X_RESULT xeXamShowSigninUI(uint32_t user_index, uint32_t users_needed,
                           uint32_t flags, bool kinect = false,
                           uint32_t kinect_tracking_id = 0) {
  // Mask values vary. Probably matching user types? Local/remote?
  // Games seem to sit and loop until we trigger sign in notification.
  if (users_needed != 1 && users_needed != 2 && users_needed != 4) {
    return X_ERROR_INVALID_PARAMETER;
  }

  if (kernel_state()->xam_state()->IsUIActive()) {
    return X_ERROR_ACCESS_DENIED;
  }

  // The dashboard signs in the profile chosen on its own sign-in screen with
  // XamUserLogonEx, then asks for the sign-in to be completed for that slot.
  // There's no profile to pick then, so complete it without the picker, and
  // announce the sign-in again as the console's sign-in UI does when it ends.
  if ((flags & static_cast<uint32_t>(SigninUiFlags::CompleteSignIn)) &&
      user_index < XUserMaxUserCount &&
      kernel_state()->xam_state()->IsUserSignedIn(user_index)) {
    // The dashboard waits for the UI to show and then close.
    kernel_state()->xam_state()->is_xam_dialog_present_.store(true);
    kernel_state()->BroadcastNotification(kXNotificationSystemUI, true);
    std::thread([]() {
      xe::threading::Sleep(kUIDelayMillis);
      // Like every sign-in notification, with the mask of all signed in slots.
      uint32_t signed_in_mask = 0;
      for (uint32_t i = 0; i < XUserMaxUserCount; i++) {
        if (kernel_state()->xam_state()->IsUserSignedIn(i)) {
          signed_in_mask |= 1u << i;
        }
      }
      kernel_state()->BroadcastNotification(kXNotificationSystemSignInChanged,
                                            signed_in_mask);
      kernel_state()->xam_state()->is_xam_dialog_present_.store(false);
      kernel_state()->BroadcastNotification(kXNotificationSystemUI, false);
    }).detach();
    return X_ERROR_SUCCESS;
  }

  if (kinect && SignInNuiFirstPlayer(kinect_tracking_id, user_index)) {
    return X_ERROR_SUCCESS;
  }

  kernel_state()->xam_state()->is_kinect_signin_present_.store(kinect);
  kernel_state()->xam_state()->is_xam_dialog_present_.store(true);

  const Emulator* emulator = kernel_state()->emulator();
  xe::ui::ImGuiDrawer* imgui_drawer = emulator->imgui_drawer();
  if (kinect) {
    return xeXamDispatchDialogAsync<ui::NuiSigninUI>(
        [&]() {
          auto* dialog = new ui::NuiSigninUI(
              imgui_drawer, emulator->input_system(),
              kernel_state()->xam_state()->profile_manager(), "Cancel");
          // Its tiles are wherever the hand is, and a hand that rests must not
          // sign anyone in.
          dialog->EnableKinectCursor(kinect_tracking_id,
                                     KinectCursor::Start::kAfterMove);
          return dialog;
        },
        [kinect_tracking_id](ui::NuiSigninUI* dialog) {
          RequestNuiSignin(kinect_tracking_id, dialog);
        },
        FinishNuiSignin);
  }

  if (ui::NuiPanelUI::IsUsed()) {
    ProfileManager* profile_manager =
        kernel_state()->xam_state()->profile_manager();
    if (users_needed > 1) {
      return xeXamDispatchDialogAsync<ui::NuiPlayersUI>(
          [&]() {
            return new ui::NuiPlayersUI(imgui_drawer, emulator->input_system(),
                                        profile_manager, users_needed);
          },
          [](ui::NuiPlayersUI* dialog) {});
    }
    return xeXamDispatchDialogAsync<ui::NuiSigninUI>(
        [&]() {
          return new ui::NuiSigninUI(
              imgui_drawer, emulator->input_system(), profile_manager, "Cancel",
              uint8_t(emulator->input_system()->GetLastUsedSlot()));
        },
        [](ui::NuiSigninUI* dialog) {});
  }

  auto close = [](ui::SigninUI* dialog) -> void {};
  return xeXamDispatchDialogAsync<ui::SigninUI>(
      [&]() {
        return new ui::SigninUI(imgui_drawer, emulator->input_system(),
                                kernel_state()->xam_state()->profile_manager(),
                                emulator->input_system()->GetLastUsedSlot(),
                                users_needed);
      },
      close);
}

X_RESULT xeXamShowCreateProfileUIEx(uint32_t user_index, dword_t flag,
                                    char* unkn2_ptr) {
  Emulator* emulator = kernel_state()->emulator();
  xe::ui::ImGuiDrawer* imgui_drawer = emulator->imgui_drawer();

  if (kernel_state()->xam_state()->IsUIActive()) {
    return X_ERROR_ACCESS_DENIED;
  }

  kernel_state()->xam_state()->is_xam_dialog_present_.store(true);

  if (ui::NuiKeyboardUI::IsUsed()) {
    return xeXamDispatchDialogAsync<ui::NuiKeyboardUI>(
        [&]() {
          return ui::NuiKeyboardUI::ForNewProfile(
              imgui_drawer, emulator->input_system(),
              kernel_state()->xam_state()->profile_manager(), true);
        },
        [](ui::NuiKeyboardUI* dialog) {});
  }

  auto close = [](ui::CreateProfileUI* dialog) -> void {};

  return xeXamDispatchDialogAsync<ui::CreateProfileUI>(
      [&]() { return new ui::CreateProfileUI(imgui_drawer, emulator); }, close);
}

dword_result_t XamShowSigninUI_entry(dword_t users_needed, dword_t flags) {
  return xeXamShowSigninUI(XUserIndexAny, users_needed, flags);
}
DECLARE_XAM_EXPORT1(XamShowSigninUI, kUserProfiles, kImplemented);

dword_result_t XamShowSigninUIEx_entry(
    dword_t users_needed, dword_t flags,
    pointer_t<XAM_OVERLAPPED> overlapped_ptr) {
  X_RESULT result = xeXamShowSigninUI(XUserIndexAny, users_needed, flags);
  if (overlapped_ptr) {
    kernel_state()->CompleteOverlappedImmediate(overlapped_ptr, result);
    return X_ERROR_IO_PENDING;
  } else {
    return result;
  }
}
DECLARE_XAM_EXPORT1(XamShowSigninUIEx, kUserProfiles, kSketchy);

dword_result_t XamShowNuiSigninUI_entry(dword_t tracking_id, dword_t user_index,
                                        dword_t flags) {
  auto result = kernel_state()->nui()->NuiHudCheck(tracking_id);
  if (result) {
    return result;
  }
  uint32_t users_needed = 1;
  uint32_t sent_flags = flags | static_cast<uint32_t>(SigninUiFlags::NUI);
  XELOGI("XamShowNuiSigninUI({:08X}, {}, {:X})", uint32_t(tracking_id),
         uint32_t(user_index), uint32_t(flags));
  // xeXamNuiHudCheck(tracking_id) = success then continue else return
  return xeXamShowSigninUI(user_index, users_needed, sent_flags, true,
                           tracking_id);
}
DECLARE_XAM_EXPORT1(XamShowNuiSigninUI, kUserProfiles, kSketchy);

dword_result_t XamShowSigninUIp_entry(dword_t user_index, dword_t users_needed,
                                      dword_t flags) {
  return xeXamShowSigninUI(user_index, users_needed, flags);
}
DECLARE_XAM_EXPORT1(XamShowSigninUIp, kUserProfiles, kImplemented);

dword_result_t XamShowCreateProfileUIEx_entry(dword_t user_index, dword_t flag,
                                              lpstring_t unkn2_ptr) {
  return xeXamShowCreateProfileUIEx(user_index, flag, unkn2_ptr);
}
DECLARE_XAM_EXPORT1(XamShowCreateProfileUIEx, kUserProfiles, kImplemented);

dword_result_t XamShowCreateProfileUI_entry(dword_t user_index, dword_t flag) {
  return xeXamShowCreateProfileUIEx(user_index, flag, 0);
}
DECLARE_XAM_EXPORT1(XamShowCreateProfileUI, kUserProfiles, kImplemented);

// kinect_tracking_id: the Kinect player whose hand can work the screen, 0 for
// none.
static X_RESULT xeXamShowAchievementsUI(uint32_t user_index, uint32_t title_id,
                                        uint32_t kinect_tracking_id = 0) {
  auto user = kernel_state()->xam_state()->GetUserProfile(user_index);
  if (!user) {
    return X_ERROR_NO_SUCH_USER;
  }

  uint32_t proper_title_id =
      title_id ? title_id : kernel_state()->xam_state()->spa_info()->title_id();

  const auto info =
      kernel_state()->xam_state()->user_tracker()->GetUserTitleInfo(
          user->xuid(), proper_title_id);

  if (!info) {
    return X_ERROR_NO_SUCH_USER;
  }

  if (kernel_state()->xam_state()->IsUIActive()) {
    return X_ERROR_ACCESS_DENIED;
  }

  kernel_state()->xam_state()->is_xam_dialog_present_.store(true);

  xe::ui::ImGuiDrawer* imgui_drawer =
      kernel_state()->emulator()->imgui_drawer();
  xe::hid::InputSystem* input_system =
      kernel_state()->emulator()->input_system();

  if (kinect_tracking_id || ui::NuiAchievementsUI::IsUsed()) {
    return xeXamDispatchDialogAsync<ui::NuiAchievementsUI>(
        [&]() {
          auto* dialog = new ui::NuiAchievementsUI(imgui_drawer, input_system,
                                                   *info, user);
          if (kinect_tracking_id) {
            dialog->EnableKinectCursor(kinect_tracking_id,
                                       KinectCursor::Start::kAfterMove);
          }
          return dialog;
        },
        [](ui::NuiAchievementsUI* dialog) {});
  }

  auto close = [](ui::GameAchievementsUI* dialog) -> void {};
  return xeXamDispatchDialogAsync<ui::GameAchievementsUI>(
      [&]() {
        return new ui::GameAchievementsUI(imgui_drawer, input_system,
                                          &info.value(), user);
      },
      close);
}

dword_result_t XamShowAchievementsUI_entry(dword_t user_index,
                                           dword_t title_id) {
  return xeXamShowAchievementsUI(user_index, title_id);
}
DECLARE_XAM_EXPORT1(XamShowAchievementsUI, kUserProfiles, kImplemented);

dword_result_t XamShowNuiAchievementsUI_entry(dword_t tracking_id,
                                              dword_t user_index,
                                              dword_t title_id) {
  return xeXamShowAchievementsUI(user_index, title_id, tracking_id);
}
DECLARE_XAM_EXPORT1(XamShowNuiAchievementsUI, kUserProfiles, kSketchy);

dword_result_t XamShowNuiGamerCardUIForXUID_entry(dword_t tracking_id,
                                                  dword_t user_index,
                                                  qword_t xuid,
                                                  dword_t unknown) {
  // There is no gamer card to show.
  XELOGI("XamShowNuiGamerCardUIForXUID({:08X}, {}, {:016X})",
         uint32_t(tracking_id), uint32_t(user_index), uint64_t(xuid));
  return X_ERROR_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamShowNuiGamerCardUIForXUID, kUI, kStub);

// Guide pages of Live open for a user signed in to it, or any for
// XUSER_INDEX_ANY, while no other system UI is up.
static bool LiveGuideAvailable(uint32_t user_index) {
  auto* xam = kernel_state()->xam_state();
  bool live = false;
  for (uint32_t i = 0; i < XUserMaxUserCount; ++i) {
    if (user_index == XUserIndexAny || user_index == i) {
      const auto* profile = xam->GetUserProfile(i);
      live |= profile && profile->IsLiveEnabled();
    }
  }
  return live && !xam->IsUIActive();
}

// kinect_tracking_id: whose hand works it too, 0 for nobody's.
static dword_result_t ShowFriends(uint32_t user_index,
                                  uint32_t kinect_tracking_id) {
  if (!LiveGuideAvailable(user_index)) {
    return X_ERROR_ACCESS_DENIED;
  }
  kernel_state()->xam_state()->is_xam_dialog_present_.store(true);

  auto* emulator = kernel_state()->emulator();
  if (ui::NuiPanelUI::IsUsed()) {
    return xeXamDispatchDialogAsync<ui::NuiFriendsUI>(
        [&]() {
          auto* dialog = new ui::NuiFriendsUI(
              emulator->imgui_drawer(), emulator->input_system(),
              emulator->live_friends(), user_index);
          if (kinect_tracking_id) {
            dialog->EnableKinectCursor(kinect_tracking_id,
                                       KinectCursor::Start::kAfterMove);
          }
          return dialog;
        },
        [](ui::NuiFriendsUI*) {});
  }
  return xeXamDispatchDialogAsync<ui::FriendsUI>(
      [&]() {
        return new ui::FriendsUI(emulator->imgui_drawer(),
                                 emulator->input_system(),
                                 emulator->live_friends(), user_index);
      },
      [](ui::FriendsUI*) {});
}

dword_result_t XamShowFriendsUI_entry(dword_t user_index) {
  return ShowFriends(user_index, 0);
}
DECLARE_XAM_EXPORT1(XamShowFriendsUI, kUserProfiles, kImplemented);

// The Kinect screens of Live first want a user signed in to it.
static X_RESULT CheckNuiLiveUser(uint32_t user_index) {
  const auto* profile = kernel_state()->xam_state()->GetUserProfile(user_index);
  return !profile                   ? X_ERROR_NO_SUCH_USER
         : profile->IsLiveEnabled() ? X_ERROR_SUCCESS
                                    : X_ERROR_NOT_LOGGED_ON;
}

dword_result_t XamShowNuiFriendsUI_entry(dword_t tracking_id,
                                         dword_t user_index) {
  if (auto result = kernel_state()->nui()->NuiHudCheck(tracking_id)) {
    return result;
  }
  if (auto result = CheckNuiLiveUser(user_index)) {
    return result;
  }
  return ShowFriends(user_index, tracking_id);
}
DECLARE_XAM_EXPORT1(XamShowNuiFriendsUI, kUserProfiles, kImplemented);

// The console's answer without a party.
dword_result_t XamShowNuiPartyUI_entry(dword_t tracking_id,
                                       dword_t user_index) {
  return X_ERROR_ACCESS_DENIED;
}
DECLARE_XAM_EXPORT1(XamShowNuiPartyUI, kUI, kStub);

dword_result_t XamShowNuiCommunitySessionsUI_entry(dword_t tracking_id,
                                                   dword_t user_index) {
  if (auto result = CheckNuiLiveUser(user_index)) {
    return result;
  }
  if (auto result = kernel_state()->nui()->NuiHudCheck(tracking_id)) {
    return result;
  }
  return X_ERROR_FUNCTION_FAILED;
}
DECLARE_XAM_EXPORT1(XamShowNuiCommunitySessionsUI, kUI, kStub);

dword_result_t XamShowGameInviteUI_entry(dword_t user_index,
                                         lpqword_t recipients_ptr,
                                         dword_t recipient_count,
                                         lpu16string_t text_ptr) {
  if (recipient_count > kFriendsLimit || (recipient_count && !recipients_ptr)) {
    return X_ERROR_INVALID_PARAMETER;
  }
  if (!LiveGuideAvailable(user_index)) {
    return X_ERROR_ACCESS_DENIED;
  }
  kernel_state()->xam_state()->is_xam_dialog_present_.store(true);

  const xe::be<uint64_t>* recipients = recipients_ptr;
  std::vector<uint64_t> xuids(recipients, recipients + recipient_count);
  std::u16string text = text_ptr ? text_ptr.value() : std::u16string();
  auto* emulator = kernel_state()->emulator();
  if (ui::NuiPanelUI::IsUsed()) {
    return xeXamDispatchDialogAsync<ui::NuiInviteUI>(
        [&]() {
          return new ui::NuiInviteUI(
              emulator->imgui_drawer(), emulator->input_system(),
              emulator->live_friends(), user_index, xuids, std::move(text));
        },
        [](ui::NuiInviteUI*) {});
  }
  return xeXamDispatchDialogAsync<ui::GameInviteUI>(
      [&]() {
        return new ui::GameInviteUI(emulator->imgui_drawer(),
                                    emulator->input_system(),
                                    emulator->live_friends(), user_index,
                                    std::move(xuids), std::move(text));
      },
      [](ui::GameInviteUI*) {});
}
DECLARE_XAM_EXPORT1(XamShowGameInviteUI, kUserProfiles, kImplemented);

static X_RESULT ShowNuiProfile(uint32_t user_index);

// Profiles are edited in the host UI, so the gamercard and profile editor only
// open and close the system UI for the title, unless Kinect is switched on.
static X_RESULT xeXamShowProfileUI(uint32_t user_index) {
  if (!kernel_state()->xam_state()->GetUserProfile(user_index)) {
    return X_ERROR_ACCESS_DENIED;
  }
  if (ui::NuiKeyboardUI::IsUsed()) {
    return ShowNuiProfile(user_index);
  }
  return xeXamDispatchWithoutDialog([]() { return X_ERROR_SUCCESS; }, 0);
}

dword_result_t XamShowGamerCardUI_entry(dword_t user_index) {
  return xeXamShowProfileUI(user_index);
}
DECLARE_XAM_EXPORT1(XamShowGamerCardUI, kUserProfiles, kSketchy);

dword_result_t XamShowEditProfileUI_entry(dword_t user_index) {
  return xeXamShowProfileUI(user_index);
}
DECLARE_XAM_EXPORT1(XamShowEditProfileUI, kUserProfiles, kSketchy);

// UI
// The Kinect Tuner's menu, for a player whose hand can choose, 0 for none.
// Waits for the choice: the label's index, the last one's when it's closed. Not
// on the UI thread.
static size_t ShowTunerMenu(const std::vector<std::string>& labels,
                            uint32_t kinect_tracking_id) {
  const Emulator* emulator = kernel_state()->emulator();
  auto chosen = std::make_shared<size_t>(labels.size() - 1);
  if (!emulator->display_window() || !emulator->imgui_drawer()) {
    return *chosen;
  }
  xe::threading::Fence fence;
  if (xeXamShowDialog<ui::NuiTunerMenuUI>(
          [&]() {
            auto* dialog = new ui::NuiTunerMenuUI(
                emulator->imgui_drawer(), emulator->input_system(), labels);
            if (kinect_tracking_id) {
              dialog->EnableKinectCursor(kinect_tracking_id,
                                         KinectCursor::Start::kAfterMove);
            }
            return dialog;
          },
          [chosen](ui::NuiTunerMenuUI* dialog) { *chosen = dialog->chosen(); },
          &fence)) {
    GuestScheduler::WaitOnFence(fence);
  }
  return *chosen;
}

static std::string TunerStepText(const TunerStepResult& step) {
  switch (step.outcome) {
    case TunerStepOutcome::kSaved:
      return fmt::format(
          "Done. The angle, {} degrees, is saved for your games.", step.angle);
    case TunerStepOutcome::kTooLow:
      return "The sensor is too low. Place it between 0.6 and 1.8 m (2 and 6 "
             "feet) above the floor and try again. Nothing was saved.";
    case TunerStepOutcome::kTimedOut:
    case TunerStepOutcome::kRefused:
    case TunerStepOutcome::kFailed:
      break;
  }
  return "Kinect could not find the floor and its viewing angle. Nothing was "
         "saved.";
}

// The console's Tuner step for the play space: the running title's own Kinect
// runtime finds the floor and the default viewing angle, and the result is
// kept for every title (xam_nui.cc). It is on a thread of its own, since it
// calls into the title and waits for the sensor.
static bool StartTunerStep(std::shared_ptr<ui::NuiTunerUI::Result> result) {
  KernelState* state = kernel_state();
  // Kept for the run, and never destroyed after the kernel is.
  static auto* thread = new object_ref<XHostThread>();
  *thread = object_ref<XHostThread>(new XHostThread(
      state, 128 * 1024, 0,
      [result]() {
        result->Set(TunerStepText(xeXamNuiRunTunerStep()));
        return 0;
      },
      state->GetSystemProcess()));
  (*thread)->set_name("Kinect Tuner");
  return XSUCCEEDED((*thread)->Create());
}

// The screen for that step. kinect_tracking_id: the player whose hand can work
// it, 0 for none.
static bool ShowTunerStep(uint32_t kinect_tracking_id, std::string back_label,
                          std::function<void(bool by_player)> closed,
                          xe::threading::Fence* closed_fence = nullptr) {
  const Emulator* emulator = kernel_state()->emulator();
  if (!emulator->display_window() || !emulator->imgui_drawer()) {
    return false;
  }
  return xeXamShowDialog<ui::NuiTunerUI>(
      [&]() {
        auto* dialog = new ui::NuiTunerUI(
            emulator->imgui_drawer(), emulator->input_system(),
            std::move(back_label), StartTunerStep);
        if (kinect_tracking_id) {
          dialog->EnableKinectCursor(kinect_tracking_id,
                                     KinectCursor::Start::kAfterMove);
        }
        return dialog;
      },
      [closed](ui::NuiTunerUI* dialog) {
        if (closed) {
          closed(dialog->IsClosing());
        }
      },
      closed_fence);
}

// For a title that asks for it: until the player closes it. Not on the UI
// thread.
static void RunTunerPlaySpaceStep(uint32_t kinect_tracking_id) {
  xe::threading::Fence fence;
  if (ShowTunerStep(kinect_tracking_id, "Close", nullptr, &fence)) {
    GuestScheduler::WaitOnFence(fence);
  }
}

dword_result_t XamShowNuiTroubleshooterUI_entry(dword_t user_index,
                                                dword_t tracking_id,
                                                dword_t flags) {
  /* Notes:
     - calls XamPackageManagerGetExperienceMode(&var) with var = 1
     - If returns less than zero or (var & 1) == 0 then get error message:
       - if XamPackageManagerGetExperienceMode = 0 then call XamShowMessageBoxUI
         - if XamShowMessageBoxUI returns 0x3e5 then XamShowNuiTroubleshooterUI
     returns 0
       - else XamShowNuiTroubleshooterUI returns 0x65b and call another func
     - else:
       - call XamNuiHudSetEngagedTrackingID(tracking_id) and doesn't care aboot
     return and set var2 = 2
       - checks if (flag & 0x800000) == 0
         - if true call XamNuiGetDeviceStatus.
           - if XamNuiGetDeviceStatus != 0 set var2 = 3
       - else var2 = 4
       - XamAppRequestLoadEx(var2);
       - if return = 0 then XamShowNuiTroubleshooterUI returns 5
       - else set buffer[8] and call
     XMsgSystemProcessCall(0xfe,0x21028,buffer,0xc);
     - XamNuiNatalCameraUpdateComplete calls
     XamShowNuiTroubleshooterUI(0xff,0,0) if param = -0x7ff8fffe
  */

  const Emulator* emulator = kernel_state()->emulator();
  xe::ui::Window* display_window = emulator->display_window();
  xe::ui::ImGuiDrawer* imgui_drawer = emulator->imgui_drawer();
  // Says that there is a problem and waits for the player to close it.
  auto show_problem = [&]() {
    if (!display_window || !imgui_drawer) {
      return;
    }
    xe::threading::Fence fence;
    if (display_window->app_context().CallInUIThreadSynchronous([&]() {
          if (ui::NuiMessageBoxUI::IsUsed()) {
            (new ui::NuiMessageBoxUI(imgui_drawer, emulator->input_system(),
                                     kKinectMissingTitle,
                                     kKinectMissingDescription, {"OK"}, 0))
                ->Then(&fence);
          } else {
            xe::ui::ImGuiDialog::ShowMessageBox(
                imgui_drawer, "NUI Troubleshooter",
                "The game has indicated there is a problem with NUI (Kinect).")
                ->Then(&fence);
          }
        })) {
      GuestScheduler::WaitOnFence(fence);
    }
  };

  // The console's Tuner opens these two parts of it as the dashboard's own
  // add-ons. With the player's system files they run here as on a console.
  constexpr std::string_view kNoiseAddOn = "dash.NuiTroubleshooter.lex";
  constexpr std::string_view kCardAddOn = "dash.FieldCalibration.lex";

  kernel_state()->xam_state()->is_xam_dialog_present_.store(true);
  std::string_view add_on;
  // 0x400000: a title that needs a Kinect and found none.
  if (flags & 0x400000) {
    show_problem();
  } else {
    const bool play_space = xeXamNuiCanRunTunerStep();
    std::vector<std::string> buttons;
    std::vector<std::string_view> add_ons;
    if (play_space) {
      buttons.push_back("Tracking and play space");
      add_ons.push_back({});
    }
    if (DashboardAddOnInstalled(kNoiseAddOn)) {
      buttons.push_back("Background noise");
      add_ons.push_back(kNoiseAddOn);
    }
    if (DashboardAddOnInstalled(kCardAddOn)) {
      buttons.push_back("Calibration card");
      add_ons.push_back(kCardAddOn);
    }
    if (add_ons.size() == size_t(play_space)) {
      // Without the add-ons, as before: the play space step, or a box.
      if (play_space) {
        RunTunerPlaySpaceStep(tracking_id);
      } else {
        show_problem();
      }
    } else {
      buttons.push_back("Cancel");
      const size_t chosen = ShowTunerMenu(buttons, tracking_id);
      if (chosen < add_ons.size()) {
        if (add_ons[chosen].empty()) {
          RunTunerPlaySpaceStep(tracking_id);
        } else {
          add_on = add_ons[chosen];
        }
      }
    }
  }
  kernel_state()->xam_state()->is_xam_dialog_present_.store(false);
  if (!add_on.empty()) {
    OpenDashboardAddOn(user_index, add_on);
  }

  return X_ERROR_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamShowNuiTroubleshooterUI, kNone, kSketchy);

dword_result_t XamShowNuiHardwareRequiredUI_entry(unknown_t unk1) {
  if (unk1 != 0) {
    return X_ERROR_INVALID_PARAMETER;
  }

  return XamShowNuiTroubleshooterUI_entry(0xff, 0, 0x400000);
}
DECLARE_XAM_EXPORT1(XamShowNuiHardwareRequiredUI, kNone, kImplemented);

// The Kinect Guide is a system app (xam 17559 0x816C3590 loads app 4 and
// returns at once; the title runs on behind it). We don't have it, so a screen
// of our own stands in for it, which the player's hand, the Guide gesture
// again, or a controller answers: back to the game, leave it, which is asked
// once more before the title is stopped, or one of the system screens a hand
// can work, which goes back to the Guide. A tile that couldn't do anything here
// isn't shown. Guest threads ask, the UI thread owns the screen.
static std::atomic<bool> nui_guide_open = false;
static ui::NuiGuideUI* nui_guide_dialog = nullptr;

bool xeXamNuiGuideIsOpen() { return nui_guide_open.load(); }

void xeXamNuiGuideClose() {
  if (!nui_guide_open.load()) {
    return;
  }
  xe::ui::Window* window = kernel_state()->emulator()->display_window();
  if (!window) {
    return;
  }
  window->app_context().CallInUIThread([]() {
    if (nui_guide_dialog) {
      nui_guide_dialog->RequestClose();
    }
  });
}

static bool ShowNuiGuide(uint32_t player, KinectCursor::Start start);

static uint32_t GetGamerscore(UserProfile* user) {
  if (const auto gamerscore =
          kernel_state()->xam_state()->user_tracker()->GetSetting(
              user, kDashboardID,
              static_cast<uint32_t>(UserSettingId::XPROFILE_GAMERCARD_CRED))) {
    const auto value = gamerscore->get_host_data();
    if (const auto* number = std::get_if<int32_t>(&value)) {
      return uint32_t(std::max(*number, 0));
    }
  }
  return 0;
}

std::optional<ui::NuiPanelUI::Player> xeXamGetGuidePlayer(
    uint32_t& user_index, bool& has_achievements) {
  has_achievements = false;
  auto* xam_state = kernel_state()->xam_state();
  // Any user counts as signed in when one is.
  if (user_index >= XUserMaxUserCount ||
      !xam_state->IsUserSignedIn(user_index)) {
    user_index = XUserIndexAny;
    for (uint32_t i = 0; i < XUserMaxUserCount; ++i) {
      if (xam_state->IsUserSignedIn(i)) {
        user_index = i;
        break;
      }
    }
  }
  UserProfile* user = user_index < XUserMaxUserCount
                          ? xam_state->GetUserProfile(user_index)
                          : nullptr;
  if (!user) {
    return std::nullopt;
  }
  const auto* spa = xam_state->spa_info();
  has_achievements = spa &&
                     xam_state->user_tracker()->GetUserTitleInfo(
                         user->xuid(), spa->title_id()) &&
                     !xam_state->achievement_manager()
                          ->GetTitleAchievements(user->xuid(), spa->title_id())
                          .empty();
  ui::NuiPanelUI::Player player;
  player.gamertag = user->name();
  player.picture = user->GetProfileIcon(XTileType::kGamerTile);
  player.gamerscore = GetGamerscore(user);
  return player;
}

void xeXamShowAchievementsFromHost(uint32_t user_index,
                                   std::function<void()> closed) {
  auto* xam_state = kernel_state()->xam_state();
  const Emulator* emulator = kernel_state()->emulator();
  const UserProfile* user = xam_state->GetUserProfile(user_index);
  const auto info = user && xam_state->spa_info()
                        ? xam_state->user_tracker()->GetUserTitleInfo(
                              user->xuid(), xam_state->spa_info()->title_id())
                        : std::nullopt;
  if (info) {
    (new ui::NuiAchievementsUI(emulator->imgui_drawer(),
                               emulator->input_system(), *info, user))
        ->set_close_callback(std::move(closed));
  }
}

bool xeXamCanShowTunerFromHost() { return xeXamNuiCanRunTunerStep(); }

void xeXamShowTunerFromHost(std::function<void()> closed) {
  ShowTunerStep(0, "Back", [closed = std::move(closed)](bool by_player) {
    if (by_player) {
      closed();
    }
  });
}

// The Guide has gone and the title plays on: it hears so as after any system
// screen, once finish, if any, is through.
static void NuiGuideBackToGame(void (*finish)() = nullptr) {
  if (kernel_state()->emulator()->is_relaunching()) {
    // The Guide went because the title is being closed: nothing is left to
    // tell, and the kernel may be gone before the wait below is over.
    nui_guide_open.store(false);
    return;
  }
  std::jthread([finish] {
    if (finish) {
      finish();
    }
    xe::threading::Sleep(kUIDelayMillis);
    nui_guide_open.store(false);
    kernel_state()->xam_state()->is_xam_dialog_present_.store(false);
    kernel_state()->xam_state()->is_kinect_signin_present_.store(false);
    kernel_state()->BroadcastNotification(kXNotificationSystemUI, false);
  }).detach();
}

// "Leave game" was chosen: asks once more, as the emulator's own menu does
// before it stops a title, then ends the title as its own exit to the
// dashboard would. UI thread.
static void NuiGuideAskToLeave(uint32_t player) {
  const Emulator* emulator = kernel_state()->emulator();
  using Choice = ui::NuiGuideUI::Choice;
  const bool dashboard = kernel_state()->title_id() == kDashboardID;
  nui_guide_dialog = new ui::NuiGuideUI(
      emulator->imgui_drawer(), emulator->input_system(),
      dashboard ? "Leave the dashboard?" : "Leave game?",
      "Anything you haven't saved will be lost.",
      {{Choice::kBack, dashboard ? "No, stay" : "No, keep playing"},
       {Choice::kLeave, "Yes, leave"}});
  // The hand that chose "Leave game" is still where a tile now is.
  nui_guide_dialog->EnableKinectCursor(player,
                                       KinectCursor::Start::kAfterLeaving);
  nui_guide_dialog->set_close_callback([dialog = nui_guide_dialog]() {
    nui_guide_dialog = nullptr;
    if (dialog->choice() != Choice::kLeave) {
      XELOGI("Kinect Guide: not leaving, back to the game");
      NuiGuideBackToGame();
      return;
    }
    XELOGI("Kinect Guide: leaving the title");
    // Nothing of the Guide may outlast the title.
    nui_guide_open.store(false);
    kernel_state()->xam_state()->is_xam_dialog_present_.store(false);
    kernel_state()->ExitToDashboardFromHost();
  });
}

// A screen opened from the Guide has gone: the Guide again if the player closed
// it, rather than the emulator, which is stopping then. UI thread.
static void NuiGuideReturn(uint32_t player, bool closed_by_player) {
  kernel_state()->xam_state()->is_kinect_signin_present_.store(false);
  if (!closed_by_player || kernel_state()->emulator()->is_relaunching() ||
      !ShowNuiGuide(player, KinectCursor::Start::kAfterMove)) {
    NuiGuideBackToGame();
    return;
  }
  XELOGI("Kinect Guide: back in the Guide");
}

// Another system screen was chosen in the Guide, by the player. guide_player:
// who the Guide was opened for, which may be anyone, and is again after it. The
// title isn't told in between: a screen stays up all the while. UI thread.
static void NuiGuideOpenScreen(ui::NuiGuideUI::Choice choice, uint32_t player,
                               uint32_t guide_player, uint32_t user_index) {
  if (kernel_state()->emulator()->is_relaunching()) {
    NuiGuideBackToGame();
    return;
  }
  nui_guide_open.store(false);
  auto* xam_state = kernel_state()->xam_state();
  const Emulator* emulator = kernel_state()->emulator();
  xe::ui::ImGuiDrawer* imgui_drawer = emulator->imgui_drawer();
  xe::hid::InputSystem* input_system = emulator->input_system();
  // The hand that chose the tile is still where another may be.
  constexpr auto kStart = KinectCursor::Start::kAfterMove;
  bool opened = false;
  switch (choice) {
    case ui::NuiGuideUI::Choice::kTuner:
      opened =
          ShowTunerStep(player, "Back", [guide_player](bool closed_by_player) {
            NuiGuideReturn(guide_player, closed_by_player);
          });
      break;
    case ui::NuiGuideUI::Choice::kSignIn:
      xam_state->is_kinect_signin_present_.store(true);
      opened = xeXamShowDialog<ui::NuiSigninUI>(
          [&]() {
            auto* dialog =
                new ui::NuiSigninUI(imgui_drawer, input_system,
                                    xam_state->profile_manager(), "Back");
            dialog->EnableKinectCursor(player, kStart);
            return dialog;
          },
          [player, guide_player](ui::NuiSigninUI* dialog) {
            if (dialog->signed_in_user() == XUserIndexAny) {
              NuiGuideReturn(guide_player, dialog->IsClosing());
              return;
            }
            RequestNuiSignin(player, dialog);
            NuiGuideBackToGame(FinishNuiSignin);
          });
      break;
    case ui::NuiGuideUI::Choice::kAchievements: {
      const UserProfile* user = xam_state->GetUserProfile(user_index);
      const auto info =
          user ? xam_state->user_tracker()->GetUserTitleInfo(
                     user->xuid(), xam_state->spa_info()->title_id())
               : std::nullopt;
      opened = info && xeXamShowDialog<ui::NuiAchievementsUI>(
                           [&]() {
                             auto* dialog = new ui::NuiAchievementsUI(
                                 imgui_drawer, input_system, *info, user);
                             dialog->EnableKinectCursor(player, kStart);
                             return dialog;
                           },
                           [guide_player](ui::NuiAchievementsUI* dialog) {
                             NuiGuideReturn(guide_player, dialog->IsClosing());
                           });
      break;
    }
    default:
      break;
  }
  if (!opened) {
    XELOGW("Kinect Guide: the screen didn't open");
    NuiGuideBackToGame();
  }
}

// Puts the Guide up for the player with the tracking ID, 0 for anyone. The
// title has been told that a system screen is up.
static bool ShowNuiGuide(uint32_t player, KinectCursor::Start start) {
  auto* xam_state = kernel_state()->xam_state();
  const Emulator* emulator = kernel_state()->emulator();
  xe::ui::ImGuiDrawer* imgui_drawer = emulator->imgui_drawer();
  xe::hid::InputSystem* input_system = emulator->input_system();
  nui_guide_open.store(true);

  using Choice = ui::NuiGuideUI::Choice;
  const bool dashboard = kernel_state()->title_id() == kDashboardID;
  std::vector<ui::NuiGuideUI::Tile> tiles;
  tiles.push_back({Choice::kBack, dashboard ? "Back" : "Back to game"});
  // Leaving the dashboard would only start it again.
  if (!dashboard || cvars::quit_on_title_exit) {
    tiles.push_back({Choice::kLeave, dashboard ? "Leave" : "Leave game"});
  }

  // The profile the player is signed in as, else the first one signed in.
  uint32_t user_index = XUserIndexAny;
  if (!kernel_state()->nui_identity()->GetPlayerUserIndex(player, user_index)) {
    user_index = XUserIndexAny;
  }
  bool has_achievements;
  const auto shown_player = xeXamGetGuidePlayer(user_index, has_achievements);
  if (has_achievements) {
    tiles.push_back({Choice::kAchievements, "Achievements"});
  }
  if (!xam_state->profile_manager()->GetAccounts()->empty()) {
    tiles.push_back({Choice::kSignIn, "Sign in"});
  }
  if (xeXamNuiCanRunTunerStep()) {
    tiles.push_back({Choice::kTuner, "Kinect Tuner"});
  }

  return xeXamShowDialog<ui::NuiGuideUI>(
      [&]() {
        nui_guide_dialog =
            new ui::NuiGuideUI(imgui_drawer, input_system, "Kinect Guide",
                               std::move(tiles), shown_player);
        nui_guide_dialog->EnableKinectCursor(player, start);
        return nui_guide_dialog;
      },
      [player, user_index](ui::NuiGuideUI* dialog) {
        nui_guide_dialog = nullptr;
        const Choice choice = dialog->choice();
        switch (choice) {
          case Choice::kBack:
            XELOGI("Kinect Guide: back to the game");
            NuiGuideBackToGame();
            break;
          case Choice::kLeave:
            XELOGI("Kinect Guide: Leave game chosen");
            NuiGuideAskToLeave(player);
            break;
          case Choice::kAchievements:
          case Choice::kSignIn:
          case Choice::kTuner:
            XELOGI("Kinect Guide: {} chosen",
                   choice == Choice::kAchievements ? "Achievements"
                   : choice == Choice::kSignIn     ? "Sign in"
                                                   : "Kinect Tuner");
            // Some titles open the Guide for player 0, anyone. The next screen
            // is for the player whose hand has worked this one.
            NuiGuideOpenScreen(
                choice,
                player ? player
                       : kernel_state()->nui_hud()->cursor_tracking_id(),
                player, user_index);
            break;
        }
      });
}

dword_result_t XamShowNuiGuideUI_entry(dword_t tracking_id, dword_t unk2) {
  auto result = kernel_state()->nui()->NuiHudCheck(tracking_id);
  if (result) {
    return result;
  }
  // 5 when another system app is up (0x816CAC60 fails).
  auto* xam_state = kernel_state()->xam_state();
  if (xam_state->IsUIActive()) {
    return X_ERROR_ACCESS_DENIED;
  }
  const Emulator* emulator = kernel_state()->emulator();
  if (!emulator->display_window() || !emulator->imgui_drawer()) {
    return X_ERROR_ACCESS_DENIED;
  }
  XELOGI("XamShowNuiGuideUI({:08X}, {:08X})", uint32_t(tracking_id),
         uint32_t(unk2));
  // Asked for with the arm, so it is worked by hand too.
  kernel_state()->nui()->BringHandsBack();
  xam_state->is_xam_dialog_present_.store(true);
  kernel_state()->BroadcastNotification(kXNotificationSystemUI, true);
  if (!ShowNuiGuide(tracking_id, KinectCursor::Start::kAtOnce)) {
    nui_guide_open.store(false);
    xam_state->is_xam_dialog_present_.store(false);
    kernel_state()->BroadcastNotification(kXNotificationSystemUI, false);
    return X_ERROR_ACCESS_DENIED;
  }
  return X_ERROR_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamShowNuiGuideUI, kNone, kSketchy);

// The console opens the profile page of its own program for the gamercard and
// for the profile editor (xam 17559 0x816C40F0 and 0x816C4B40, message 0x21008
// to gamerprofile.xex), and returns at once. A screen of ours stands in for it:
// the way to the Avatar Editor, the games with their achievements, and the
// name. Like the Guide's, the screens it opens come back to it, and the title
// is told only when the last one has gone. All of it on the UI thread.
using NuiProfileChoice = ui::NuiProfileUI::Choice;
static bool OpenNuiProfile(
    uint32_t user_index, NuiProfileChoice back_from = NuiProfileChoice::kClose,
    uint32_t back_from_title = 0);

// A screen opened from the profile page has gone: the page again if the player
// closed it, rather than the emulator, which is stopping then.
static void NuiProfileReturn(uint32_t user_index, bool closed_by_player,
                             NuiProfileChoice back_from,
                             uint32_t back_from_title = 0) {
  if (!closed_by_player || kernel_state()->emulator()->is_relaunching() ||
      !OpenNuiProfile(user_index, back_from, back_from_title)) {
    NuiGuideBackToGame();
  }
}

static void NuiProfileStartAvatarEditor(uint32_t user_index) {
  XELOGI("Profile: starting the Avatar Editor for user {}", user_index);
  if (!LaunchAvatarEditorFromHost(user_index)) {
    NuiGuideBackToGame();
    return;
  }
  // Nothing of the page may outlast the title.
  kernel_state()->xam_state()->is_xam_dialog_present_.store(false);
}

// The Avatar Editor runs in place of the title. A game may have something to
// lose, so it is asked about first, as when it is left from the Guide.
static void NuiProfileOpenAvatarEditor(uint32_t user_index) {
  if (kernel_state()->title_id() == kDashboardID) {
    NuiProfileStartAvatarEditor(user_index);
    return;
  }
  const Emulator* emulator = kernel_state()->emulator();
  using Choice = ui::NuiGuideUI::Choice;
  auto* question = new ui::NuiGuideUI(
      emulator->imgui_drawer(), emulator->input_system(), "Leave game?",
      "The Avatar Editor closes it. Anything you haven't saved will be lost.",
      {{Choice::kBack, "No, keep playing"}, {Choice::kLeave, "Yes, leave"}});
  question->EnableKinectCursor(0, KinectCursor::Start::kAfterLeaving);
  question->set_close_callback([question, user_index]() {
    if (question->choice() == Choice::kLeave) {
      NuiProfileStartAvatarEditor(user_index);
    } else {
      NuiProfileReturn(user_index, question->IsClosing(),
                       NuiProfileChoice::kAvatar);
    }
  });
}

static void NuiProfileOpenScreen(const ui::NuiProfileUI& page,
                                 uint32_t user_index) {
  auto* xam_state = kernel_state()->xam_state();
  const Emulator* emulator = kernel_state()->emulator();
  const UserProfile* user = xam_state->GetUserProfile(user_index);
  if (!user || emulator->is_relaunching()) {
    NuiGuideBackToGame();
    return;
  }
  using Choice = NuiProfileChoice;
  switch (page.choice()) {
    case Choice::kAvatar:
      NuiProfileOpenAvatarEditor(user_index);
      return;
    case Choice::kName: {
      auto* keyboard = ui::NuiKeyboardUI::ForNewName(
          emulator->imgui_drawer(), emulator->input_system(),
          xam_state->profile_manager(), user->xuid(), [user_index]() {
            // As for any other setting of a profile.
            kernel_state()->BroadcastNotification(
                kXNotificationSystemProfileSettingChanged, 1u << user_index);
          });
      keyboard->set_close_callback([keyboard, user_index]() {
        NuiProfileReturn(user_index, keyboard->IsClosing(), Choice::kName);
      });
      return;
    }
    case Choice::kAchievements: {
      const uint32_t title_id = page.chosen_title();
      const auto titles =
          xam_state->user_tracker()->GetPlayedTitles(user->xuid());
      const auto title = std::ranges::find(titles, title_id, &TitleInfo::id);
      if (title == titles.cend()) {
        NuiProfileReturn(user_index, true, Choice::kAchievements);
        return;
      }
      auto* achievements = new ui::NuiAchievementsUI(
          emulator->imgui_drawer(), emulator->input_system(), *title, user);
      achievements->EnableKinectCursor(0, KinectCursor::Start::kAfterMove);
      achievements->set_close_callback([achievements, user_index, title_id]() {
        NuiProfileReturn(user_index, achievements->IsClosing(),
                         Choice::kAchievements, title_id);
      });
      return;
    }
    default:
      NuiGuideBackToGame();
      return;
  }
}

// back_from: what the player comes back from, kClose when the page was asked
// for. False when the user has signed out.
static bool OpenNuiProfile(uint32_t user_index, NuiProfileChoice back_from,
                           uint32_t back_from_title) {
  auto* user = kernel_state()->xam_state()->GetUserProfile(user_index);
  if (!user) {
    return false;
  }
  const Emulator* emulator = kernel_state()->emulator();
  auto* page = new ui::NuiProfileUI(
      emulator->imgui_drawer(), emulator->input_system(), user,
      GetGamerscore(user), AvatarEditorInstalled(), back_from, back_from_title);
  // Any player's hand, as only the user is named.
  page->EnableKinectCursor(0, KinectCursor::Start::kAfterMove);
  page->set_close_callback(
      [page, user_index]() { NuiProfileOpenScreen(*page, user_index); });
  return true;
}

static X_RESULT ShowNuiProfile(uint32_t user_index) {
  auto* xam_state = kernel_state()->xam_state();
  const Emulator* emulator = kernel_state()->emulator();
  if (xam_state->IsUIActive() || !emulator->display_window() ||
      !emulator->imgui_drawer()) {
    return X_ERROR_ACCESS_DENIED;
  }
  xam_state->is_xam_dialog_present_.store(true);
  kernel_state()->BroadcastNotification(kXNotificationSystemUI, true);
  bool opened = false;
  emulator->display_window()->app_context().CallInUIThreadSynchronous(
      [&]() { opened = OpenNuiProfile(user_index); });
  if (!opened) {
    xam_state->is_xam_dialog_present_.store(false);
    kernel_state()->BroadcastNotification(kXNotificationSystemUI, false);
    return X_ERROR_ACCESS_DENIED;
  }
  return X_ERROR_SUCCESS;
}

XLanguage xeGetLanguage(bool extended_languages_support);

// Only XUI's string tables, which titles that don't link XUI can load through
// xam.
static std::mutex xui_lock;
static bool xui_initialized = false;
static std::unordered_set<uint32_t> xui_string_tables;

dword_result_t XuiInit_entry(lpdword_t params) {
  // The parameters start with their size.
  if (params && *params > 0xC) {
    return 0x8000FFFF;
  }
  std::lock_guard<std::mutex> lock(xui_lock);
  if (xui_initialized) {
    return 1;
  }
  xui_initialized = true;
  return X_E_SUCCESS;
}
DECLARE_XAM_EXPORT1(XuiInit, kUI, kSketchy);

dword_result_t XuiUninit_entry() {
  std::lock_guard<std::mutex> lock(xui_lock);
  xui_initialized = false;
  return X_E_SUCCESS;
}
DECLARE_XAM_EXPORT1(XuiUninit, kUI, kSketchy);

static std::optional<std::u16string> ReadXuiString(
    std::span<const uint8_t> data, size_t* offset, size_t length) {
  if (*offset + length * 2 > data.size()) {
    return std::nullopt;
  }
  std::u16string string(length, u'\0');
  for (size_t i = 0; i < length; ++i) {
    string[i] =
        char16_t(xe::load_and_swap<uint16_t>(data.data() + *offset + i * 2));
  }
  *offset += length * 2;
  return string;
}

// A file in an XUIZ package, the archive XUI resources keep their files in.
// Version 1 names the files in UTF-16 and version 3 in UTF-8, with the same
// entries otherwise.
static std::optional<std::span<const uint8_t>> FindXuiPackageFile(
    std::span<const uint8_t> package, const std::string_view name) {
  constexpr uint32_t kXuiPackageMagic = 0x5855495A;  // XUIZ
  if (package.size() < 0x16 ||
      xe::load_and_swap<uint32_t>(package.data()) != kXuiPackageMagic) {
    return std::nullopt;
  }
  const uint32_t version = xe::load_and_swap<uint32_t>(package.data() + 4);
  if (version != 1 && version != 3) {
    return std::nullopt;
  }
  const size_t data_start =
      0x16 + size_t(xe::load_and_swap<uint32_t>(package.data() + 0x10));
  const uint16_t file_count =
      xe::load_and_swap<uint16_t>(package.data() + 0x14);
  size_t offset = 0x16;
  for (uint16_t i = 0; i < file_count; ++i) {
    if (offset + 9 > package.size()) {
      return std::nullopt;
    }
    const uint32_t size = xe::load_and_swap<uint32_t>(package.data() + offset);
    const uint32_t file_offset =
        xe::load_and_swap<uint32_t>(package.data() + offset + 4);
    const size_t name_length = package[offset + 8];
    offset += 9;
    std::string file_name;
    if (version == 3) {
      if (offset + name_length > package.size()) {
        return std::nullopt;
      }
      file_name.assign(reinterpret_cast<const char*>(package.data() + offset),
                       name_length);
      if (!::utf8::is_valid(file_name)) {
        return std::nullopt;
      }
      offset += name_length;
    } else {
      auto wide_name = ReadXuiString(package, &offset, name_length);
      if (!wide_name) {
        return std::nullopt;
      }
      file_name = xe::to_utf8(*wide_name);
    }
    if (xe::utf8::equal_case(file_name, name)) {
      if (data_start + file_offset + size > package.size()) {
        return std::nullopt;
      }
      return package.subspan(data_start + file_offset, size);
    }
  }
  return std::nullopt;
}

// An XUIS string table, empty strings stand for missing ones. Version 1 has
// UTF-16 strings after their length and version 2 NUL-terminated UTF-8 ones.
static std::optional<std::vector<std::u16string>> ParseXuiStringTable(
    std::span<const uint8_t> data, uint8_t* out_flags) {
  constexpr uint32_t kXuiStringTableMagic = 0x58554953;  // XUIS
  if (data.size() < 0xC ||
      xe::load_and_swap<uint32_t>(data.data()) != kXuiStringTableMagic ||
      (data[4] != 1 && data[4] != 2)) {
    return std::nullopt;
  }
  const uint8_t version = data[4];
  const uint8_t flags = data[5];
  std::vector<std::u16string> strings(
      xe::load_and_swap<uint16_t>(data.data() + 0xA));
  size_t offset = 0xC;
  auto read_string = [&]() -> std::optional<std::u16string> {
    if (version == 2) {
      if (offset >= data.size()) {
        return std::nullopt;
      }
      const auto start = data.begin() + offset;
      const auto end = std::find(start, data.end(), uint8_t(0));
      if (end == data.end()) {
        return std::nullopt;
      }
      const size_t length = size_t(end - start);
      const std::string_view text(
          reinterpret_cast<const char*>(data.data() + offset), length);
      if (!::utf8::is_valid(text)) {
        return std::nullopt;
      }
      offset += length + 1;
      return xe::to_utf16(text);
    }
    if (offset + 2 > data.size()) {
      return std::nullopt;
    }
    const uint16_t length = xe::load_and_swap<uint16_t>(data.data() + offset);
    offset += 2;
    return ReadXuiString(data, &offset, length);
  };
  for (auto& string : strings) {
    auto value = read_string();
    if (!value) {
      return std::nullopt;
    }
    string = std::move(*value);
    // Indexed tables have nothing after the string, the others an id or a key.
    if (flags & 2) {
      continue;
    }
    if (flags & 1) {
      offset += 4;
    } else if (!read_string()) {
      return std::nullopt;
    }
  }
  if (offset > data.size()) {
    return std::nullopt;
  }
  *out_flags = flags;
  return strings;
}

X_HRESULT LoadXuiStringTable(XModule& module, std::string_view section,
                             std::string_view file_name, uint32_t* table_ptr) {
  auto memory = kernel_state()->memory();
  uint32_t section_data = 0;
  uint32_t section_size = 0;
  if (XFAILED(module.GetSection(section, &section_data, &section_size))) {
    return X_E_FAIL;
  }
  const std::span<const uint8_t> resource(
      memory->TranslateVirtual<const uint8_t*>(section_data), section_size);

  // XUI's locale follows the console language, a translation is in a folder
  // named after it.
  std::optional<std::span<const uint8_t>> localized;
  std::optional<std::span<const uint8_t>> unlocalized = resource;
  if (!file_name.empty()) {
    const uint32_t locale_ptr =
        kernel_state()->xam_state()->GetLanguageFallbackAddress(
            static_cast<uint32_t>(xeGetLanguage(false)));
    if (locale_ptr) {
      const std::string locale = xe::to_utf8(xe::load_and_swap<std::u16string>(
          memory->TranslateVirtual(locale_ptr)));
      if (!locale.empty()) {
        localized = FindXuiPackageFile(resource,
                                       locale + "\\" + std::string(file_name));
      }
    }
    unlocalized = FindXuiPackageFile(resource, file_name);
  }
  const auto& table_file = localized ? localized : unlocalized;
  if (!table_file) {
    return X_E_FAIL;
  }

  *table_ptr = 0;
  uint8_t flags = 0;
  auto strings = ParseXuiStringTable(*table_file, &flags);
  if (!strings) {
    return X_E_INVALIDARG;
  }
  // Strings a translation leaves empty come from the untranslated table.
  if (localized && unlocalized && (flags & 2)) {
    uint8_t unlocalized_flags = 0;
    auto fallback = ParseXuiStringTable(*unlocalized, &unlocalized_flags);
    if (fallback) {
      for (size_t i = 0; i < std::min(strings->size(), fallback->size()); ++i) {
        if ((*strings)[i].empty()) {
          (*strings)[i] = (*fallback)[i];
        }
      }
    }
  }

  // The string count, a pointer to each string or 0, then the strings.
  uint32_t table_size = 4 + 4 * uint32_t(strings->size());
  for (const auto& string : *strings) {
    if (!string.empty()) {
      table_size += uint32_t(string.size() + 1) * 2;
    }
  }
  const uint32_t table = memory->SystemHeapAlloc(table_size);
  if (!table) {
    return X_E_FAIL;
  }
  auto table_data = memory->TranslateVirtual<uint8_t*>(table);
  xe::store_and_swap<uint32_t>(table_data, uint32_t(strings->size()));
  uint32_t string_address = table + 4 + 4 * uint32_t(strings->size());
  for (size_t i = 0; i < strings->size(); ++i) {
    const auto& string = (*strings)[i];
    if (string.empty()) {
      xe::store_and_swap<uint32_t>(table_data + 4 + i * 4, 0);
      continue;
    }
    xe::store_and_swap<uint32_t>(table_data + 4 + i * 4, string_address);
    auto chars = memory->TranslateVirtual<char16_t*>(string_address);
    xe::copy_and_swap(chars, string.data(), string.size());
    chars[string.size()] = u'\0';
    string_address += uint32_t(string.size() + 1) * 2;
  }
  {
    std::lock_guard<std::mutex> lock(xui_lock);
    xui_string_tables.insert(table);
  }
  *table_ptr = table;
  return X_E_SUCCESS;
}

uint32_t LookupXuiStringTable(uint32_t table, uint32_t index) {
  {
    std::lock_guard<std::mutex> lock(xui_lock);
    if (!xui_string_tables.contains(table)) {
      return 0;
    }
  }
  auto table_data = kernel_state()->memory()->TranslateVirtual<uint8_t*>(table);
  if (index >= xe::load_and_swap<uint32_t>(table_data)) {
    return 0;
  }
  return xe::load_and_swap<uint32_t>(table_data + 4 + index * 4);
}

dword_result_t XuiLoadStringTableFromFile_entry(lpu16string_t path,
                                                lpdword_t table_ptr) {
  if (!path || !table_ptr) {
    return X_E_INVALIDARG;
  }
  // section://<module handle>,<section>#<file in its package>
  const std::string url = xe::to_utf8(path.value());
  constexpr std::string_view kSectionScheme = "section://";
  if (!xe::utf8::starts_with_case(url, kSectionScheme)) {
    XELOGW("XuiLoadStringTableFromFile: unsupported path {}", url);
    return X_E_FAIL;
  }
  std::string_view location =
      std::string_view(url).substr(kSectionScheme.size());
  const size_t comma = location.find(',');
  uint32_t hmodule = 0;
  if (comma == std::string_view::npos ||
      std::from_chars(location.data(), location.data() + comma, hmodule, 16)
              .ptr != location.data() + comma ||
      !hmodule) {
    return X_E_FAIL;
  }
  location.remove_prefix(comma + 1);
  const size_t hash = location.find('#');
  const std::string section(location.substr(0, hash));
  const std::string_view file_name = hash == std::string_view::npos
                                         ? std::string_view()
                                         : location.substr(hash + 1);

  auto module = XModule::GetFromHModule(
      kernel_state(), kernel_state()->memory()->TranslateVirtual(hmodule));
  if (!module) {
    return X_E_FAIL;
  }
  uint32_t table = *table_ptr;
  const X_HRESULT result =
      LoadXuiStringTable(*module, section, file_name, &table);
  *table_ptr = table;
  return result;
}
DECLARE_XAM_EXPORT1(XuiLoadStringTableFromFile, kUI, kSketchy);

pointer_result_t XuiLookupStringTableByIndex_entry(dword_t table,
                                                   dword_t index) {
  return LookupXuiStringTable(table, index);
}
DECLARE_XAM_EXPORT1(XuiLookupStringTableByIndex, kUI, kImplemented);

dword_result_t XuiFreeStringTable_entry(dword_t table) {
  {
    std::lock_guard<std::mutex> lock(xui_lock);
    if (!xui_string_tables.erase(table)) {
      return X_E_INVALIDARG;
    }
  }
  kernel_state()->memory()->SystemHeapFree(table);
  return X_E_SUCCESS;
}
DECLARE_XAM_EXPORT1(XuiFreeStringTable, kUI, kImplemented);

}  // namespace xam
}  // namespace kernel
}  // namespace xe

DECLARE_XAM_EMPTY_REGISTER_EXPORTS(UI);
