/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/ui/nui_players_ui.h"

#include <algorithm>
#include <map>

#include "third_party/fmt/include/fmt/format.h"
#include "xenia/hid/input_system.h"
#include "xenia/kernel/xam/ui/nui_keyboard_ui.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

NuiPlayersUI::NuiPlayersUI(xe::ui::ImGuiDrawer* imgui_drawer,
                           xe::hid::InputSystem* input_system,
                           ProfileManager* profile_manager, uint32_t players)
    : NuiPanelUI(imgui_drawer, input_system, kWideSize),
      profile_manager_(profile_manager),
      places_(std::min<uint32_t>(players, XUserMaxUserCount)) {
  held_.fill(UINT16_MAX);
  LoadProfiles();
  // Whoever is signed in has a place from the start.
  size_t next = 0;
  for (uint8_t i = 0; i < XUserMaxUserCount && next < places_.size(); ++i) {
    if (const auto* profile = profile_manager_->GetProfile(i)) {
      places_[next].user_index = i;
      places_[next].xuid = profile->xuid();
      ++next;
    }
  }
}

NuiPlayersUI::~NuiPlayersUI() {
  for (Profile& profile : profiles_) {
    ReleasePicture(std::move(profile.picture));
  }
}

void NuiPlayersUI::LoadProfiles() {
  for (Profile& profile : profiles_) {
    ReleasePicture(std::move(profile.picture));
  }
  profiles_.clear();
  for (const auto& [xuid, account] : *profile_manager_->GetAccounts()) {
    Profile& profile = profiles_.emplace_back();
    profile.xuid = xuid;
    profile.gamertag = account.GetGamertagString();
    profile.picture = LoadPicture(profile_manager_->GetAccountIcon(xuid));
  }
}

void NuiPlayersUI::OnUncovered() {
  LoadProfiles();
  note_.clear();
  held_.fill(UINT16_MAX);
}

std::string NuiPlayersUI::GetLogResult() const {
  if (!signed_in_) {
    return "nobody signed in";
  }
  std::string result = "signed in:";
  for (const Place& place : places_) {
    if (place.user_index < XUserMaxUserCount) {
      result += fmt::format(" user {}", place.user_index);
    }
  }
  return result;
}

NuiPlayersUI::Place* NuiPlayersUI::FindPlace(uint8_t user_index) {
  const auto it = std::ranges::find(places_, user_index, &Place::user_index);
  return it != places_.end() ? &*it : nullptr;
}

bool NuiPlayersUI::PickProfile(Place& place, int32_t direction) {
  const auto current = std::ranges::find(profiles_, place.xuid, &Profile::xuid);
  const int32_t count = int32_t(profiles_.size());
  int32_t index = current != profiles_.end()
                      ? int32_t(current - profiles_.begin())
                      : (direction > 0 ? -1 : count);
  for (int32_t i = 0; i < count; ++i) {
    index = (index + direction + count) % count;
    const uint64_t xuid = profiles_[size_t(index)].xuid;
    const bool taken = std::ranges::any_of(places_, [&](const Place& other) {
      return &other != &place && other.user_index < XUserMaxUserCount &&
             other.xuid == xuid;
    });
    if (!taken) {
      place.xuid = xuid;
      return true;
    }
  }
  return false;
}

void NuiPlayersUI::TakePlace(Place& place, uint8_t user_index) {
  place = Place();
  if (PickProfile(place, 1)) {
    place.user_index = user_index;
    note_.clear();
  } else {
    note_ = "There is no profile left. Press Y to create one.";
  }
}

bool NuiPlayersUI::AnyTaken() const {
  return std::ranges::any_of(places_, [](const Place& place) {
    return place.user_index < XUserMaxUserCount;
  });
}

bool NuiPlayersUI::AllReady() const {
  return AnyTaken() && std::ranges::all_of(places_, [](const Place& place) {
           return place.user_index >= XUserMaxUserCount || place.ready;
         });
}

void NuiPlayersUI::SignIn() {
  if (IsClosing() || !AnyTaken()) {
    return;
  }
  std::map<uint8_t, uint64_t> profiles;
  for (const Place& place : places_) {
    if (place.user_index < XUserMaxUserCount) {
      profiles[place.user_index] = place.xuid;
    }
  }
  profile_manager_->LoginMultiple(profiles);
  signed_in_ = true;
  ClosePanel();
}

void NuiPlayersUI::Press(uint8_t user_index) {
  if (Place* place = FindPlace(user_index)) {
    if (!place->ready) {
      place->ready = true;
    } else if (AllReady()) {
      SignIn();
    }
  } else if (Place* free_place = FindPlace(XUserIndexAny)) {
    TakePlace(*free_place, user_index);
  }
}

void NuiPlayersUI::HandleControllers() {
  constexpr int32_t kStickMoved = 16000;
  for (uint8_t i = 0; i < XUserMaxUserCount; ++i) {
    uint16_t buttons = 0;
    hid::X_INPUT_STATE state;
    if (input_system_ &&
        input_system_->GetStateForUI(i, 1, &state) == X_ERROR_SUCCESS) {
      buttons = state.gamepad.buttons;
      const int32_t x = int16_t(state.gamepad.thumb_lx);
      buttons |= x <= -kStickMoved  ? hid::X_INPUT_GAMEPAD_DPAD_LEFT
                 : x >= kStickMoved ? hid::X_INPUT_GAMEPAD_DPAD_RIGHT
                                    : 0;
    }
    uint16_t pressed = buttons & ~held_[i];
    held_[i] = buttons;
    if (!i) {
      const std::pair<ImGuiKey, uint16_t> kKeys[] = {
          {ImGuiKey_Enter, hid::X_INPUT_GAMEPAD_A},
          {ImGuiKey_LeftArrow, hid::X_INPUT_GAMEPAD_DPAD_LEFT},
          {ImGuiKey_RightArrow, hid::X_INPUT_GAMEPAD_DPAD_RIGHT},
      };
      for (const auto& [key, button] : kKeys) {
        pressed |= ImGui::IsKeyPressed(key, false) ? button : 0;
      }
    }
    if (pressed & hid::X_INPUT_GAMEPAD_A) {
      Press(i);
    }
    Place* place = FindPlace(i);
    if (place && !place->ready) {
      if (pressed & hid::X_INPUT_GAMEPAD_DPAD_LEFT) {
        PickProfile(*place, -1);
      } else if (pressed & hid::X_INPUT_GAMEPAD_DPAD_RIGHT) {
        PickProfile(*place, 1);
      }
    }
    if (pressed & hid::X_INPUT_GAMEPAD_START) {
      SignIn();
    } else if (pressed & hid::X_INPUT_GAMEPAD_Y) {
      OnTile(kCreate);
    }
    if (IsClosing()) {
      return;
    }
  }
}

void NuiPlayersUI::OnBack() {
  // One step back for the player who pressed it, and out for the last one.
  for (uint8_t i = 0; input_system_ && i < XUserMaxUserCount; ++i) {
    hid::X_INPUT_STATE state;
    Place* place = FindPlace(i);
    if (!place ||
        input_system_->GetStateForUI(i, 1, &state) != X_ERROR_SUCCESS ||
        !(state.gamepad.buttons &
          (hid::X_INPUT_GAMEPAD_B | hid::X_INPUT_GAMEPAD_BACK))) {
      continue;
    }
    if (place->ready) {
      place->ready = false;
      return;
    }
    const auto taken = std::ranges::count_if(places_, [](const Place& other) {
      return other.user_index < XUserMaxUserCount;
    });
    if (taken > 1) {
      *place = Place();
      return;
    }
  }
  ClosePanel();
}

void NuiPlayersUI::OnTile(int32_t id) {
  if (IsClosing()) {
    return;
  }
  if (id == kStart) {
    SignIn();
  } else if (id == kBack) {
    ClosePanel();
  } else if (id == kCreate) {
    Cover(NuiKeyboardUI::ForNewProfile(imgui_drawer(), input_system_,
                                       profile_manager_, false));
  } else if (id >= kFirstPlace && size_t(id - kFirstPlace) < places_.size()) {
    // The mouse.
    Place& place = places_[size_t(id - kFirstPlace)];
    if (place.user_index < XUserMaxUserCount) {
      place.ready = false;
      PickProfile(place, 1);
      return;
    }
    for (uint8_t i = 0; i < XUserMaxUserCount; ++i) {
      if (!FindPlace(i)) {
        TakePlace(place, i);
        return;
      }
    }
  }
}

void NuiPlayersUI::DrawPanel(ImGuiIO& io) {
  HandleControllers();

  DrawTitle("Sign in");
  WriteText(kMargin, 26.0f, 24.0f, kTextColor,
            fmt::format("Up to {} players can join", places_.size()));
  WriteText(
      kMargin, 58.0f, 18.0f, kQuietTextColor,
      note_.empty() ? "Every player picks with their own controller" : note_);

  // The buttons are taken from each controller for itself, so only the mouse
  // presses the tiles.
  ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
  constexpr float kTop = 96.0f;
  constexpr float kPlaceHeight = 306.0f;
  const float area_width = panel_size().x - 2.0f * kMargin;
  const float width = (area_width - kTileGap * float(places_.size() - 1)) /
                      float(places_.size());
  auto draw_tile = [&](int32_t id, const Rect& rect, const TileLook& look,
                       bool selected) {
    const bool pressed = PlaceItem(id, rect);
    DrawTileFace(rect, look, selected || IsPointedAt(id));
    if (pressed) {
      OnTile(id);
    }
  };
  for (size_t i = 0; i < places_.size(); ++i) {
    const Place& place = places_[i];
    TileLook look = {.icon = Icon::kController, .label = "Press A"};
    const auto profile =
        std::ranges::find(profiles_, place.xuid, &Profile::xuid);
    const bool taken =
        place.user_index < XUserMaxUserCount && profile != profiles_.end();
    if (taken) {
      look = {.label = profile->gamertag,
              .note = place.ready ? "Ready" : "Left or right to change",
              .is_player = true,
              .picture = profile->picture.get(),
              .state = fmt::format("{}", place.user_index + 1)};
    }
    draw_tile(
        kFirstPlace + int32_t(i),
        {kMargin + float(i) * (width + kTileGap), kTop, width, kPlaceHeight},
        look, taken && !place.ready);
  }
  const float third = (area_width - kTileGap * 2.0f) / 3.0f;
  const float lower_top = kTop + kPlaceHeight + kTileGap;
  const std::pair<int32_t, const char*> kLower[] = {
      {kStart, "Start"}, {kCreate, "Create profile"}, {kBack, "Back"}};
  for (size_t i = 0; i < std::size(kLower); ++i) {
    draw_tile(
        kLower[i].first,
        {kMargin + float(i) * (third + kTileGap), lower_top, third, 60.0f},
        {.label = kLower[i].second}, kLower[i].first == kStart && AllReady());
  }
  ImGui::PopItemFlag();
  DrawFooter({}, {{"A", AllReady() ? "Start" : "Choose"},
                  {"Y", "Create profile"},
                  {"B", "Back"}});
}

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe
