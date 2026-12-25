/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/ui/nui_keyboard_ui.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <utility>

#include "third_party/fmt/include/fmt/format.h"
#include "third_party/imgui/imgui_internal.h"
#include "xenia/base/cvar.h"
#include "xenia/base/logging.h"
#include "xenia/base/string.h"
#include "xenia/base/string_util.h"
#include "xenia/hid/input_system.h"
#include "xenia/kernel/xam/profile_manager.h"

DECLARE_bool(allow_nui_initialization);

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

namespace {

constexpr ImVec2 kSize(1200.0f, 640.0f);
constexpr float kEdge = 30.0f;
constexpr float kInner = kSize.x - 2.0f * kEdge;
constexpr float kGap = 8.0f;
constexpr float kLineTop = 88.0f;
constexpr float kLineHeight = 66.0f;
constexpr float kKeysTop = 172.0f;
constexpr float kKeyHeight = 70.0f;
constexpr float kSideWidth = 150.0f;
constexpr float kKeysLeft = kEdge + kSideWidth + 12.0f;
constexpr uint32_t kColumns = 10;
constexpr uint32_t kRows = 4;
constexpr float kKeyWidth =
    (kSize.x - 2.0f * kKeysLeft - float(kColumns - 1) * kGap) / float(kColumns);
constexpr float kKeysHeight =
    float(kRows) * kKeyHeight + float(kRows - 1) * kGap;
constexpr float kBottomTop = kKeysTop + kKeysHeight + kGap;
constexpr float kBottomHeight = 96.0f;
constexpr float kBottomWidth = (kInner - 3.0f * kGap) / 4.0f;

// The keys of each page in the console's order, from the tables at 0x917D1A98,
// 0x917D1B24 and 0x917D1C34 of vk.xex 17559. The console's other two pages have
// a fifth row, the digits, which are on the letters page here.
constexpr std::u32string_view kLetterKeys =
    U"1234567890qwertyuiopasdfghjkl-zxcvbnm_@.";
constexpr std::u32string_view kSymbolKeys =
    U",;:'\"!?¡¿%[]{}`$£«»#<>()€¥¤~^\\|=*/+-@_&.";
constexpr std::u32string_view kAccentKeys =
    U"àáâãäåñèéêëþçýìíîïùúûòóôõðø×œæßÿºª.üµš_ö";
constexpr std::u32string_view kAccentCapitals =
    U"ÀÁÂÃÄÅÑÈÉÊËÞÇÝÌÍÎÏÙÚÛÒÓÔÕÐØ×ŒÆßŸºª.ÜµŠ_Ö";
static_assert(kLetterKeys.size() == kColumns * kRows);
static_assert(kSymbolKeys.size() == kLetterKeys.size());
static_assert(kAccentKeys.size() == kLetterKeys.size());
static_assert(kAccentCapitals.size() == kLetterKeys.size());

// Someone who types with a controller has a hand in front of the sensor too.
// It chooses nothing until they have put the controller down.
constexpr auto kHandAfterTyping = std::chrono::seconds(10);

constexpr float kDisabledOpacity = 0.36f;
// Of what is written on a dark key.
constexpr float kDisabledLabelOpacity = 0.65f;

ImU32 Fade(ImU32 color, float opacity) {
  const uint32_t alpha = (color >> IM_COL32_A_SHIFT) & 0xFF;
  return (color & ~IM_COL32_A_MASK) |
         (uint32_t(float(alpha) * opacity) << IM_COL32_A_SHIFT);
}

// The rules of a gamertag, for a request that asks for one.
NuiKeyboardUI::Request GamertagRequest(std::string title,
                                       ProfileManager* profile_manager) {
  NuiKeyboardUI::Request request;
  request.title = std::move(title);
  request.description =
      "Choose a gamertag: up to 15 letters and numbers, a letter first.";
  request.max_units = 15;
  request.plain_only = true;
  request.is_valid = [profile_manager](const std::string& gamertag) {
    return profile_manager->IsGamertagValid(gamertag);
  };
  return request;
}

// A control character has no place in a line of text.
bool IsPrintable(char32_t character) {
  return character >= 0x20 && !(character >= 0x7F && character < 0xA0);
}

}  // namespace

NuiKeyboardUI::NuiKeyboardUI(xe::ui::ImGuiDrawer* imgui_drawer,
                             xe::hid::InputSystem* input_system,
                             Request request)
    : NuiPanelUI(imgui_drawer, input_system, kSize),
      request_(std::move(request)),
      text_(request_.max_units) {
  // A title may give only one of the two.
  if (request_.title.empty()) {
    request_.title = request_.description.empty()
                         ? "Keyboard"
                         : std::exchange(request_.description, {});
  }
  text_.Set(request_.text);
  if (request_.highlighted) {
    text_.Highlight();
  }
  SetFirstTile(request_.start_on_done ? int32_t(kDone)
                                      : kFirstKey + int32_t(kColumns));
  // Any player's hand, as nothing says who is asked.
  EnableKinectCursor(0, KinectCursor::Start::kAfterMove);
}

bool NuiKeyboardUI::IsUsed() { return cvars::allow_nui_initialization; }

NuiKeyboardUI* NuiKeyboardUI::ForNewProfile(xe::ui::ImGuiDrawer* imgui_drawer,
                                            xe::hid::InputSystem* input_system,
                                            ProfileManager* profile_manager,
                                            bool sign_in_first) {
  Request request = GamertagRequest("Create profile", profile_manager);
  request.on_done = [profile_manager,
                     sign_in_first](const std::string& gamertag) {
    profile_manager->CreateProfile(
        gamertag, sign_in_first && profile_manager->GetAccountCount() == 0);
  };
  return new NuiKeyboardUI(imgui_drawer, input_system, std::move(request));
}

NuiKeyboardUI* NuiKeyboardUI::ForNewName(xe::ui::ImGuiDrawer* imgui_drawer,
                                         xe::hid::InputSystem* input_system,
                                         ProfileManager* profile_manager,
                                         uint64_t xuid,
                                         std::function<void()> on_changed) {
  Request request = GamertagRequest("Change name", profile_manager);
  if (const auto* account = profile_manager->GetAccount(xuid)) {
    request.text = account->GetGamertagString();
    request.highlighted = true;
  }
  request.on_done = [profile_manager, xuid,
                     on_changed](const std::string& gamertag) {
    const auto* account = profile_manager->GetAccount(xuid);
    if (!account || account->GetGamertagString() == gamertag) {
      return;
    }
    X_XAMACCOUNTINFO changed = *account;
    // Nothing of a longer name may stay behind the new one.
    std::ranges::fill(changed.gamertag, u'\0');
    xe::string_util::copy_and_swap_truncating(
        changed.gamertag, xe::to_utf16(gamertag), std::size(changed.gamertag));
    if (!profile_manager->UpdateAccount(xuid, &changed)) {
      XELOGE("Change name: the profile couldn't be written");
      return;
    }
    on_changed();
  };
  return new NuiKeyboardUI(imgui_drawer, input_system, std::move(request));
}

std::string NuiKeyboardUI::GetLogText() const {
  return fmt::format("{}\nDefault text: \"{}\"", request_.description,
                     request_.hidden ? "(hidden)" : request_.text);
}

std::string NuiKeyboardUI::GetLogResult() const {
  if (cancelled_) {
    return "cancelled";
  }
  return request_.hidden ? "entered (hidden)"
                         : fmt::format("entered \"{}\"", text());
}

void NuiKeyboardUI::OnUnattendedDismiss() {
  // Enters the text it opened with, as pressing Done straight away would. That
  // isn't an answer where something is to be made of it.
  cancelled_ = request_.on_done != nullptr;
}

char32_t NuiKeyboardUI::KeyCharacter(uint32_t index) const {
  switch (page_) {
    case Page::kSymbols:
      return kSymbolKeys[index];
    case Page::kAccents:
      return (caps_ ? kAccentCapitals : kAccentKeys)[index];
    default: {
      const char32_t letter = kLetterKeys[index];
      return caps_ && letter >= U'a' && letter <= U'z' ? letter - U'a' + U'A'
                                                       : letter;
    }
  }
}

bool NuiKeyboardUI::IsAllowed(char32_t character) const {
  if (!request_.plain_only) {
    return IsPrintable(character);
  }
  return character == U' ' || (character >= U'0' && character <= U'9') ||
         (character >= U'A' && character <= U'Z') ||
         (character >= U'a' && character <= U'z');
}

std::string NuiKeyboardUI::ShownText(bool to_cursor) const {
  if (request_.hidden) {
    return KeyboardText::Encode(
        std::u32string(to_cursor ? text_.cursor() : text_.length(), U'\u2022'));
  }
  std::string text = to_cursor ? text_.text_before_cursor() : text_.text();
  // A title's own text may have more than one line.
  std::ranges::replace(text, '\n', ' ');
  return text;
}

bool NuiKeyboardUI::CanFinish() const {
  return !request_.is_valid || request_.is_valid(text_.text());
}

void NuiKeyboardUI::Type(char32_t character) {
  if (IsAllowed(character)) {
    text_.Insert(character);
    last_change_ = Clock::now();
  }
}

void NuiKeyboardUI::Paste() {
  const char* clipboard = ImGui::GetClipboardText();
  if (!clipboard) {
    return;
  }
  for (char32_t character : KeyboardText::Decode(clipboard)) {
    Type(character);
  }
}

void NuiKeyboardUI::ChangePage(Page page) {
  if (!request_.plain_only) {
    page_ = page_ == page ? Page::kLetters : page;
  }
}

void NuiKeyboardUI::OnTile(int32_t id) {
  if (IsClosing()) {
    return;
  }
  last_change_ = Clock::now();
  switch (id) {
    case kCancel:
      OnBack();
      break;
    case kDone:
      if (CanFinish()) {
        cancelled_ = false;
        if (request_.on_done) {
          request_.on_done(text_.text());
        }
        ClosePanel();
      }
      break;
    case kBackspace:
      text_.Backspace();
      break;
    case kSpace:
      Type(U' ');
      break;
    case kCursorLeft:
      text_.MoveLeft();
      break;
    case kCursorRight:
      text_.MoveRight();
      break;
    case kSymbols:
      ChangePage(Page::kSymbols);
      break;
    case kAccents:
      ChangePage(Page::kAccents);
      break;
    case kCaps:
      caps_ = !caps_;
      break;
    default: {
      const uint32_t key = uint32_t(id - kFirstKey);
      if (key < kColumns * kRows) {
        Type(KeyCharacter(key));
      }
      break;
    }
  }
}

void NuiKeyboardUI::ReadKeyboard(ImGuiIO& io) {
  // A real keyboard types and doesn't move over the keys on the screen, as on
  // the console. ImGui would have Space and Enter press the marked key.
  const ImGuiID owner = ImGui::GetID("##Typing");
  for (ImGuiKey key : {ImGuiKey_Space, ImGuiKey_Enter, ImGuiKey_KeypadEnter,
                       ImGuiKey_Tab, ImGuiKey_LeftArrow, ImGuiKey_RightArrow,
                       ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_Home,
                       ImGuiKey_End, ImGuiKey_PageUp, ImGuiKey_PageDown,
                       // These have a meaning of their own to ImGui as well.
                       ImGuiKey_GamepadFaceLeft, ImGuiKey_GamepadFaceUp,
                       ImGuiKey_GamepadL1, ImGuiKey_GamepadR1}) {
    ImGui::SetKeyOwner(key, owner);
  }
  // Keeps what is typed from the title and from the emulator's hotkeys, as a
  // text field does.
  ImGui::GetCurrentContext()->PlatformImeData.WantTextInput = true;

  bool used = !io.InputQueueCharacters.empty();
  // With Alt, Ctrl is AltGr, which types.
  if (!io.KeyCtrl || io.KeyAlt) {
    for (ImWchar character : io.InputQueueCharacters) {
      Type(char32_t(character));
    }
  }
  io.InputQueueCharacters.resize(0);

  auto pressed = [&used](ImGuiKey key, bool repeat = true) {
    const bool is_pressed = ImGui::IsKeyPressed(key, repeat);
    used |= is_pressed;
    return is_pressed;
  };
  if (pressed(ImGuiKey_Backspace)) {
    OnTile(kBackspace);
  }
  if (pressed(ImGuiKey_Delete)) {
    text_.Delete();
    last_change_ = Clock::now();
  }
  if (pressed(ImGuiKey_LeftArrow)) {
    OnTile(kCursorLeft);
  }
  if (pressed(ImGuiKey_RightArrow)) {
    OnTile(kCursorRight);
  }
  if (pressed(ImGuiKey_Home)) {
    text_.MoveToStart();
    last_change_ = Clock::now();
  }
  if (pressed(ImGuiKey_End)) {
    text_.MoveToEnd();
    last_change_ = Clock::now();
  }
  if (io.KeyCtrl && !io.KeyAlt && pressed(ImGuiKey_V, false)) {
    Paste();
  }
  const bool enter = ImGui::IsKeyDown(ImGuiKey_Enter) ||
                     ImGui::IsKeyDown(ImGuiKey_KeypadEnter);
  if (enter && !enter_held_) {
    OnTile(kDone);
  }
  enter_held_ = enter;
  if (used || enter) {
    last_used_ = Clock::now();
  }
}

void NuiKeyboardUI::ReadController(ImGuiIO& io) {
  // A, B, Back and the D-pad are ImGui's and the panel's.
  constexpr std::pair<ImGuiKey, int32_t> kButtons[] = {
      {ImGuiKey_GamepadFaceLeft, kBackspace},
      {ImGuiKey_GamepadFaceUp, kSpace},
      {ImGuiKey_GamepadL1, kCursorLeft},
      {ImGuiKey_GamepadR1, kCursorRight},
  };
  for (const auto& [key, tile] : kButtons) {
    if (ImGui::IsKeyPressed(key)) {
      OnTile(tile);
    }
  }
  if (ImGui::IsKeyPressed(ImGuiKey_GamepadL3, false)) {
    OnTile(kCaps);
  }
  if (ImGui::IsKeyPressed(ImGuiKey_GamepadStart, false)) {
    OnTile(kDone);
  }

  // The drawer passes a controller on only while one of its buttons is held,
  // so the triggers and the stick are read here.
  constexpr uint8_t kTriggerPressed = 100;
  constexpr int32_t kStickMoved = 16000;
  bool left_trigger = false;
  bool right_trigger = false;
  ImGuiKey direction = ImGuiKey_None;
  for (uint32_t i = 0; input_system_ && i < XUserMaxUserCount; ++i) {
    hid::X_INPUT_STATE state;
    if (input_system_->GetStateForUI(i, 1, &state) != X_ERROR_SUCCESS) {
      continue;
    }
    left_trigger |= state.gamepad.left_trigger >= kTriggerPressed;
    right_trigger |= state.gamepad.right_trigger >= kTriggerPressed;
    const int32_t x = int16_t(state.gamepad.thumb_lx);
    const int32_t y = int16_t(state.gamepad.thumb_ly);
    if (std::max(std::abs(x), std::abs(y)) >= kStickMoved) {
      direction =
          std::abs(x) > std::abs(y)
              ? (x < 0 ? ImGuiKey_GamepadDpadLeft : ImGuiKey_GamepadDpadRight)
              : (y < 0 ? ImGuiKey_GamepadDpadDown : ImGuiKey_GamepadDpadUp);
    }
  }
  if (left_trigger && !left_trigger_held_) {
    OnTile(kSymbols);
  }
  if (right_trigger && !right_trigger_held_) {
    OnTile(kAccents);
  }
  left_trigger_held_ = left_trigger;
  right_trigger_held_ = right_trigger;

  const auto now = Clock::now();
  const bool turned = direction != stick_direction_;
  if (direction != ImGuiKey_None && (turned || now >= stick_repeat_)) {
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    io.AddKeyEvent(direction, true);
    io.AddKeyEvent(direction, false);
    stick_repeat_ = now + std::chrono::milliseconds(turned ? 400 : 120);
  }
  stick_direction_ = direction;

  bool used =
      left_trigger || right_trigger || stick_direction_ != ImGuiKey_None;
  for (int32_t key = ImGuiKey_GamepadStart; key <= ImGuiKey_GamepadR3; ++key) {
    used |= ImGui::IsKeyDown(ImGuiKey(key));
  }
  if (used) {
    last_used_ = now;
    // A mouse moved before hides what a controller's A would press.
    ImGui::SetNavCursorVisible(true);
  }
}

bool NuiKeyboardUI::IsHandLost() {
  const auto now = Clock::now();
  ImVec2 hand;
  const ImVec2 min = At(0.0f, kLineTop);
  const ImVec2 max = At(kSize.x, kSize.y);
  // An arm that hangs down is under the panel.
  if (now - last_used_ >= kHandAfterTyping && kinect_cursor().hovered() < 0 &&
      kinect_cursor().GetPosition(hand) && hand.x >= min.x && hand.x < max.x &&
      hand.y >= min.y && hand.y < max.y) {
    // Not over Cancel or Done, which the hand may have yet to move to press.
    const float side = (kBottomWidth + kEdge) * scale();
    if (hand.y < At(0.0f, kBottomTop).y ||
        (hand.x >= min.x + side && hand.x < max.x - side)) {
      hand_lost_last_ = now;
    }
  }
  // Tracking puts a hand elsewhere for a frame now and then.
  if (now - hand_lost_last_ > std::chrono::milliseconds(500)) {
    hand_lost_since_ = now;
  }
  return now - hand_lost_since_ >= std::chrono::seconds(1);
}

void NuiKeyboardUI::DrawHeading() const {
  // Each as wide as the other leaves it, smaller when it would be cut off.
  auto fitting = [this](float size, std::string_view text, float room) {
    const float width = TextWidth(size * scale(), text) / scale();
    return width > room ? std::max(size * room / width, size * 0.6f) : size;
  };
  const bool alone = request_.description.empty();
  const float title_size =
      fitting(32.0f, request_.title, alone ? kInner : kInner * 0.45f);
  ImDrawList* draw_list = ImGui::GetWindowDrawList();
  draw_list->PushClipRect(At(kEdge, 0.0f), At(kSize.x - kEdge, kLineTop), true);
  const float title_width =
      TextWidth(title_size * scale(), request_.title) / scale();
  WriteTextRight(kSize.x - kEdge, 24.0f + (32.0f - title_size) * 0.5f,
                 title_size, kTextColor, request_.title);
  if (!alone) {
    const float room = std::max(kInner - title_width - 30.0f, kInner * 0.4f);
    const float width =
        TextWidth(21.0f * scale(), request_.description) / scale();
    if (width <= room) {
      WriteText(kEdge, 36.0f, 21.0f, kQuietTextColor, request_.description);
    } else {
      WriteTextWrapped(kEdge, 22.0f, room, 18.0f, kQuietTextColor,
                       request_.description, 3);
    }
  }
  draw_list->PopClipRect();
}

void NuiKeyboardUI::DrawTextLine() {
  const Rect line = {kEdge, kLineTop, kInner, kLineHeight};
  ImDrawList* draw_list = ImGui::GetWindowDrawList();
  DrawRect(line, IM_COL32_WHITE);
  draw_list->AddRect(At(line.x, line.y),
                     At(line.x + line.width, line.y + line.height), kGreen,
                     0.0f, 2.0f * scale());

  const std::string count =
      fmt::format("{} of {}", text_.units(), text_.max_units());
  WriteTextRight(line.x + line.width - 16.0f, line.y + 23.0f, 20.0f,
                 IM_COL32(0x6D, 0x76, 0x7C, 0xFF), count);
  const float count_width = TextWidth(20.0f * scale(), count) / scale();

  constexpr float kTextSize = 34.0f;
  const float left = line.x + 18.0f;
  const float room = line.width - 18.0f - count_width - 40.0f;
  const std::string text = ShownText(false);
  const float cursor =
      TextWidth(kTextSize * scale(), ShownText(true)) / scale();
  // Long text is moved so that the cursor stays in sight.
  const float shift = std::max(cursor - room, 0.0f);
  draw_list->PushClipRect(At(left - 2.0f, line.y),
                          At(left + room + 6.0f, line.y + line.height), true);
  if (text_.highlighted()) {
    const float width = TextWidth(kTextSize * scale(), text) / scale();
    DrawRect({left - shift - 2.0f, line.y + 14.0f, width + 4.0f, 38.0f},
             Fade(kGreen, 0.35f));
  }
  WriteText(left - shift, line.y + 16.0f, kTextSize, kTextColor, text);
  const float since_change =
      std::chrono::duration<float>(Clock::now() - last_change_).count();
  if (since_change < 0.6f || std::fmod(since_change, 1.2f) < 0.7f) {
    DrawRect({left - shift + cursor + 1.0f, line.y + 14.0f, 3.0f, 38.0f},
             kGreen);
  }
  draw_list->PopClipRect();

  // As on the emulator's own box.
  ImGui::SetCursorScreenPos(At(line.x, line.y));
  ImGui::InvisibleButton("##Text",
                         ImVec2(line.width * scale(), line.height * scale()));
  ImGui::PushStyleColor(ImGuiCol_PopupBg, IM_COL32_WHITE);
  ImGui::PushStyleColor(ImGuiCol_Text, kTextColor);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 8.0f));
  if (ImGui::BeginPopupContextItem("##TextMenu")) {
    if (ImGui::MenuItem("Paste")) {
      Paste();
    }
    ImGui::EndPopup();
  }
  ImGui::PopStyleVar();
  ImGui::PopStyleColor(2);
}

float NuiKeyboardUI::BadgeWidth(std::string_view button) {
  return button.size() == 1 ? 28.0f : TextWidth(17.0f, button) + 20.0f;
}

void NuiKeyboardUI::DrawBadge(float x, float center_y, std::string_view button,
                              float opacity) const {
  constexpr float kHeight = 28.0f;
  const float width = BadgeWidth(button);
  const bool round = button.size() == 1;
  ImU32 color = IM_COL32(0x2E, 0x34, 0x38, 0xFF);
  if (button == "X") {
    color = IM_COL32(0x2B, 0x6C, 0xC4, 0xFF);
  } else if (button == "Y") {
    color = IM_COL32(0xC9, 0x97, 0x1A, 0xFF);
  } else if (button == "B") {
    color = IM_COL32(0xB9, 0x3A, 0x32, 0xFF);
  }
  ImDrawList* draw_list = ImGui::GetWindowDrawList();
  const ImVec2 min = At(x, center_y - kHeight * 0.5f);
  const ImVec2 max = At(x + width, center_y + kHeight * 0.5f);
  const float rounding = (round ? kHeight * 0.5f : 7.0f) * scale();
  draw_list->AddRectFilled(min, max, Fade(color, opacity), rounding);
  draw_list->AddRect(min, max, Fade(IM_COL32(255, 255, 255, 191), opacity),
                     rounding, 2.0f * scale());
  const float text_width = TextWidth(17.0f * scale(), button) / scale();
  WriteText(x + (width - text_width) * 0.5f, center_y - 8.5f, 17.0f,
            Fade(IM_COL32_WHITE, opacity), button);
}

void NuiKeyboardUI::DrawCommand(int32_t id, const Rect& rect,
                                std::string_view button, std::string_view label,
                                bool enabled, bool lit, int32_t arrow) {
  const bool pressed = PlaceItem(id, rect, enabled);
  DrawTileBack(rect, enabled && IsSelected(id), lit,
               enabled ? 1.0f : kDisabledOpacity);
  const float opacity = enabled ? 1.0f : kDisabledLabelOpacity;

  const bool wide = rect.width > kSideWidth;
  const float size = wide ? 26.0f : 22.0f;
  const float label_width = TextWidth(size * scale(), label) / scale();
  const float arrow_width = arrow ? 20.0f : 0.0f;
  const float center_x = rect.x + rect.width * 0.5f;
  const float center_y = rect.y + rect.height * 0.5f;
  const ImU32 white = Fade(IM_COL32_WHITE, opacity);
  const float badge_width = BadgeWidth(button);
  if (wide) {
    const float left = center_x - (badge_width + 12.0f + label_width) * 0.5f;
    DrawBadge(left, center_y, button, opacity);
    WriteText(left + badge_width + 12.0f, center_y - size * 0.5f, size, white,
              label);
  } else {
    DrawBadge(center_x - badge_width * 0.5f, center_y - 17.0f, button, opacity);
    const float left = center_x - (label_width + arrow_width) * 0.5f;
    const float middle = center_y + 19.0f;
    WriteText(left + (arrow < 0 ? arrow_width : 0.0f), middle - size * 0.5f,
              size, white, label);
    if (arrow) {
      const float base =
          arrow < 0 ? left + 13.0f : left + label_width + arrow_width - 13.0f;
      const float tip = base + float(arrow) * 13.0f;
      // Clockwise either way.
      const float up = float(arrow) * -7.5f;
      ImGui::GetWindowDrawList()->AddTriangleFilled(
          At(base, middle + up), At(tip, middle), At(base, middle - up), white);
    }
  }
  if (pressed) {
    OnTile(id);
  }
}

void NuiKeyboardUI::DrawKeys() {
  for (uint32_t row = 0; row < kRows; ++row) {
    for (uint32_t column = 0; column < kColumns; ++column) {
      const int32_t id = kFirstKey + int32_t(row * kColumns + column);
      const Rect rect = {kKeysLeft + float(column) * (kKeyWidth + kGap),
                         kKeysTop + float(row) * (kKeyHeight + kGap), kKeyWidth,
                         kKeyHeight};
      const char32_t character = KeyCharacter(row * kColumns + column);
      const bool enabled = IsAllowed(character);
      const bool pressed = PlaceItem(id, rect, enabled);
      const bool selected = enabled && IsSelected(id);
      const float opacity = enabled ? 1.0f : kDisabledOpacity;
      if (selected) {
        DrawTileBack(rect, true);
      } else {
        const ImVec2 min = At(rect.x, rect.y);
        const ImVec2 max = At(rect.x + rect.width, rect.y + rect.height);
        const ImU32 top = Fade(IM_COL32_WHITE, opacity);
        const ImU32 bottom = Fade(IM_COL32(0xE9, 0xEC, 0xEE, 0xFF), opacity);
        ImDrawList* draw_list = ImGui::GetWindowDrawList();
        draw_list->AddRectFilledMultiColor(min, max, top, top, bottom, bottom);
        draw_list->AddRect(min, max,
                           Fade(IM_COL32(0xAA, 0xB0, 0xB5, 0xFF), opacity),
                           0.0f, std::max(1.0f, scale()));
      }
      constexpr float kLetterSize = 32.0f;
      const std::string label = KeyboardText::Encode({&character, 1});
      const float width = TextWidth(kLetterSize * scale(), label) / scale();
      WriteText(rect.x + (rect.width - width) * 0.5f,
                rect.y + (rect.height - kLetterSize) * 0.5f, kLetterSize,
                Fade(selected ? IM_COL32_WHITE : kTextColor, opacity), label);
      if (pressed) {
        OnTile(id);
      }
    }
  }

  const bool more = !request_.plain_only;
  constexpr float kThird = (kKeysHeight - 2.0f * kGap) / 3.0f;
  constexpr float kHalf = (kKeysHeight - kGap) / 2.0f;
  constexpr float kRight = kSize.x - kEdge - kSideWidth;
  DrawCommand(kCursorLeft, {kEdge, kKeysTop, kSideWidth, kThird}, "LB",
              "Cursor", true, false, -1);
  DrawCommand(kSymbols, {kEdge, kKeysTop + kThird + kGap, kSideWidth, kThird},
              "LT", "Symbols", more, page_ == Page::kSymbols);
  DrawCommand(kCaps,
              {kEdge, kKeysTop + 2.0f * (kThird + kGap), kSideWidth, kThird},
              "L stick", "Caps", true, caps_);
  DrawCommand(kCursorRight, {kRight, kKeysTop, kSideWidth, kHalf}, "RB",
              "Cursor", true, false, 1);
  DrawCommand(kAccents, {kRight, kKeysTop + kHalf + kGap, kSideWidth, kHalf},
              "RT", "Accents", more, page_ == Page::kAccents);

  auto bottom = [](int32_t index) {
    return Rect{kEdge + float(index) * (kBottomWidth + kGap), kBottomTop,
                kBottomWidth, kBottomHeight};
  };
  const bool can_finish = CanFinish();
  DrawCommand(kCancel, bottom(0), "B", "Cancel", true);
  DrawCommand(kBackspace, bottom(1), "X", "Backspace", true);
  DrawCommand(kSpace, bottom(2), "Y", "Space", true);
  DrawCommand(kDone, bottom(3), "Start", "Done", can_finish);

  // To the panel's corner and, sideways, as far as the hand goes. No farther
  // down than the panel: an arm that hangs at someone's side is under it.
  constexpr float kFar = 2000.0f;
  constexpr float kDepth = kSize.y - kBottomTop;
  TrackHand(kCancel, {-kFar, kBottomTop, kFar + kEdge + kBottomWidth, kDepth},
            true);
  if (can_finish) {
    TrackHand(kDone,
              {kSize.x - kEdge - kBottomWidth, kBottomTop,
               kFar + kEdge + kBottomWidth, kDepth},
              true);
  }
}

void NuiKeyboardUI::DrawHelp() {
  if (IsHandLost()) {
    WriteText(kEdge, kSize.y - 48.0f, 32.0f, kTextColor,
              "To type, use a controller or a keyboard.");
  } else {
    WriteText(kEdge, kSize.y - 42.0f, 20.0f, kQuietTextColor,
              "Type with a controller or a keyboard");
  }
  WriteTextRight(kSize.x - kEdge, kSize.y - 42.0f, 20.0f, kQuietTextColor,
                 ClockText());
}

void NuiKeyboardUI::DrawPanel(ImGuiIO& io) {
  ReadKeyboard(io);
  ReadController(io);
  if (Clock::now() - last_used_ < kHandAfterTyping) {
    WaitForMove();
  }
  DrawHeading();
  DrawTextLine();
  DrawKeys();
  DrawHelp();
}

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe
