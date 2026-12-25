/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/ui/nui_profile_ui.h"

#include <algorithm>

#include "third_party/fmt/include/fmt/format.h"
#include "xenia/base/string.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/xam/user_profile.h"
#include "xenia/kernel/xam/user_tracker.h"
#include "xenia/kernel/xam/xam_state.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

namespace {

constexpr float kTop = 96.0f;
constexpr float kHeight = 380.0f;
constexpr float kSideWidth = 156.0f;
constexpr size_t kGamesPerPage = 4;

// Someone with a controller has a hand in front of the sensor too. It chooses
// nothing until they have put the controller down.
constexpr auto kHandAfterController = std::chrono::seconds(10);

std::string Count(size_t count, const char* one, const char* more) {
  return fmt::format("{} {}", count, count == 1 ? one : more);
}

}  // namespace

NuiProfileUI::NuiProfileUI(xe::ui::ImGuiDrawer* imgui_drawer,
                           xe::hid::InputSystem* input_system,
                           const UserProfile* profile, uint32_t gamerscore,
                           bool with_avatar, Choice back_from,
                           uint32_t back_from_title)
    : NuiPanelUI(imgui_drawer, input_system, kWideSize),
      with_avatar_(with_avatar) {
  gamertag_ = profile->name();
  gamerscore_ = WithSeparators(gamerscore) + " G";
  picture_ = LoadPicture(profile->GetProfileIcon(XTileType::kGamerTile));

  SetFirstTile(back_from == Choice::kName ? kName
               : with_avatar_             ? kAvatar
                                          : kGames);

  size_t achievements = 0;
  for (const TitleInfo& title :
       kernel_state()->xam_state()->user_tracker()->GetPlayedTitles(
           profile->xuid())) {
    achievements += title.unlocked_achievements_count;
    if (back_from == Choice::kAchievements && title.id == back_from_title) {
      page_ = Page::kGames;
      const size_t place = games_.size() % kGamesPerPage;
      first_shown_ = games_.size() - place;
      SetFirstTile(kFirstGame + int32_t(place));
    }
    Game& game = games_.emplace_back();
    game.title_id = title.id;
    game.name = xe::to_utf8(title.title_name);
    std::erase(game.name, '\0');
    if (game.name.empty()) {
      game.name = fmt::format("{:08X}", title.id);
    }
    game.note = fmt::format(
        "{} of {}, {} G", title.unlocked_achievements_count,
        Count(title.achievements_count, "achievement", "achievements"),
        WithSeparators(title.title_earned_gamerscore));
    game.picture = LoadPicture(title.icon);
  }
  games_text_ = Count(games_.size(), "game", "games");
  achievements_text_ = Count(achievements, "achievement", "achievements");
}

NuiProfileUI::~NuiProfileUI() {
  ReleasePicture(std::move(picture_));
  for (Game& game : games_) {
    ReleasePicture(std::move(game.picture));
  }
}

std::string NuiProfileUI::GetLogResult() const {
  switch (choice_) {
    case Choice::kAvatar:
      return "Avatar";
    case Choice::kName:
      return "Name";
    case Choice::kAchievements:
      return fmt::format("achievements of {:08X}", chosen_title_);
    default:
      return "closed";
  }
}

void NuiProfileUI::CloseWith(Choice choice) {
  choice_ = choice;
  ClosePanel();
}

void NuiProfileUI::OnBack() {
  if (page_ == Page::kProfile) {
    CloseWith(Choice::kClose);
    return;
  }
  GoTo(Page::kProfile, page_ == Page::kGames                ? kGames
                       : waiting_choice_ == Choice::kAvatar ? kAvatar
                                                            : kName);
}

void NuiProfileUI::GoTo(Page page, int32_t tile) {
  page_ = page;
  StartFromTile(tile);
  // The hand is where a tile now is.
  WaitForMove();
}

void NuiProfileUI::OnHandTile(int32_t id) {
  if (id == kAvatar || id == kName) {
    waiting_choice_ = id == kAvatar ? Choice::kAvatar : Choice::kName;
    GoTo(Page::kNeedsController, kNeedsControllerGoOn);
    return;
  }
  OnTile(id);
}

void NuiProfileUI::OnTile(int32_t id) {
  if (IsClosing()) {
    return;
  }
  switch (id) {
    case kBack:
    case kGamesBack:
    case kNeedsControllerBack:
      OnBack();
      break;
    case kAvatar:
      CloseWith(Choice::kAvatar);
      break;
    case kName:
      CloseWith(Choice::kName);
      break;
    case kNeedsControllerGoOn:
      CloseWith(waiting_choice_);
      break;
    case kGames:
      first_shown_ = 0;
      GoTo(Page::kGames, games_.empty() ? kGamesBack : kFirstGame);
      break;
    case kGamesUp:
      first_shown_ -= std::min(first_shown_, kGamesPerPage);
      RestartHold();
      break;
    case kGamesDown:
      if (first_shown_ + kGamesPerPage < games_.size()) {
        first_shown_ += kGamesPerPage;
      }
      RestartHold();
      break;
    default: {
      const size_t index = first_shown_ + size_t(id - kFirstGame);
      if (id >= kFirstGame && index < games_.size()) {
        chosen_title_ = games_[index].title_id;
        CloseWith(Choice::kAchievements);
      }
      break;
    }
  }
}

bool NuiProfileUI::IsControllerInUse() {
  for (int32_t key = ImGuiKey_GamepadStart; key <= ImGuiKey_GamepadR3; ++key) {
    if (ImGui::IsKeyDown(ImGuiKey(key))) {
      controller_used_ = Clock::now();
      break;
    }
  }
  return Clock::now() - controller_used_ < kHandAfterController;
}

void NuiProfileUI::DrawPanel(ImGuiIO& io) {
  if (IsControllerInUse()) {
    WaitForMove();
  }
  switch (page_) {
    case Page::kProfile:
      DrawProfile();
      break;
    case Page::kGames:
      DrawGames();
      break;
    case Page::kNeedsController:
      DrawNeedsController();
      break;
  }
}

void NuiProfileUI::DrawProfile() {
  DrawTitle("Profile");
  DrawPlayerPicture(picture_.get(), kMargin, kTop, 140.0f);
  WriteText(kMargin, 250.0f, 24.0f, kTextColor, gamertag_);
  WriteText(kMargin, 282.0f, 20.0f, kQuietTextColor, gamerscore_);
  WriteText(kMargin, 332.0f, 18.0f, kQuietTextColor, games_text_);
  WriteText(kMargin, 359.0f, 18.0f, kQuietTextColor, achievements_text_);

  constexpr float kLeft = 250.0f;
  const float width = (panel_size().x - kMargin - kLeft - kTileGap) * 0.5f;
  constexpr float kRowHeight = (kHeight - kTileGap) * 0.5f;
  constexpr float kLowerTop = kTop + kRowHeight + kTileGap;
  const float right = kLeft + width + kTileGap;
  if (with_avatar_) {
    DrawTile(kAvatar, {kLeft, kTop, width, kRowHeight},
             {.icon = Icon::kShirt,
              .label = "Avatar",
              .note = "Opens the Avatar Editor"});
  }
  const TileLook games = {.icon = Icon::kController,
                          .label = "Games",
                          .note = "Your games and achievements"};
  DrawTile(kGames,
           with_avatar_
               ? Rect{right, kTop, width, kRowHeight}
               : Rect{kLeft, kTop, width * 2.0f + kTileGap, kRowHeight},
           games);
  DrawTile(
      kName, {kLeft, kLowerTop, width, kRowHeight},
      {.icon = Icon::kPencil, .label = "Name", .note = "Change your name"});
  DrawTile(kBack, {right, kLowerTop, width, kRowHeight},
           {.icon = Icon::kBack, .label = "Back"});
  DrawFooter("Hold your hand over a tile to choose it");
}

void NuiProfileUI::DrawGames() {
  DrawTitle("Games");
  WriteText(kMargin, 24.0f, 24.0f, kTextColor, gamertag_);
  const bool paged = games_.size() > kGamesPerPage;
  const size_t shown = std::min(games_.size() - first_shown_, kGamesPerPage);
  WriteText(kMargin, 56.0f, 18.0f, kQuietTextColor,
            paged ? fmt::format("{} to {} of {}, {}", first_shown_ + 1,
                                first_shown_ + shown, games_text_, gamerscore_)
                  : fmt::format("{}, {}", games_text_, gamerscore_));

  constexpr float kLeft = kMargin + kSideWidth + kTileGap;
  const float right_column = panel_size().x - kMargin - kSideWidth;
  const float end = paged ? right_column - kTileGap : panel_size().x - kMargin;
  const float width = (end - kLeft - kTileGap) * 0.5f;
  constexpr float kRowHeight = (kHeight - kTileGap) * 0.5f;
  constexpr float kLowerTop = kTop + kRowHeight + kTileGap;
  for (size_t i = 0; i < shown; ++i) {
    const Game& game = games_[first_shown_ + i];
    DrawTile(kFirstGame + int32_t(i),
             {kLeft + (i % 2 ? width + kTileGap : 0.0f),
              i < 2 ? kTop : kLowerTop, width, kRowHeight},
             {.icon = Icon::kController,
              .label = game.name,
              .note = game.note,
              .picture = game.picture.get()});
  }
  if (games_.empty()) {
    WriteTextWrapped(kLeft + 30.0f, kTop + 130.0f, end - kLeft - 60.0f, 26.0f,
                     kTextColor, "No games yet.");
    WriteTextWrapped(kLeft + 30.0f, kTop + 172.0f, end - kLeft - 60.0f, 20.0f,
                     kQuietTextColor,
                     "A game shows up here once you have played it.");
  }
  DrawTile(kGamesBack, {kMargin, kTop, kSideWidth, kHeight},
           {.icon = Icon::kBack, .label = "Back"});
  if (paged) {
    DrawTile(kGamesUp, {right_column, kTop, kSideWidth, kRowHeight},
             {.icon = Icon::kUp, .label = "Up"});
    DrawTile(kGamesDown, {right_column, kLowerTop, kSideWidth, kRowHeight},
             {.icon = Icon::kDown, .label = "Down"});
  }
  DrawFooter(games_.empty() ? "Hold your hand over Back to go back"
                            : "Hold your hand over a game to see its "
                              "achievements");
}

void NuiProfileUI::DrawNeedsController() {
  const bool avatar = waiting_choice_ == Choice::kAvatar;
  DrawTitle(avatar ? "Avatar" : "Name");

  // Not a tile to look at: a hand held there does nothing.
  constexpr float kLeft = kMargin + 300.0f + kTileGap;
  const Rect rect = {kLeft, kTop, panel_size().x - kMargin - kLeft, kHeight};
  const bool pressed = PlaceItem(kNeedsControllerGoOn, rect);
  DrawRect(rect, IM_COL32(255, 255, 255, 115));
  if (IsSelected(kNeedsControllerGoOn)) {
    ImGui::GetWindowDrawList()->AddRect(
        At(rect.x, rect.y), At(rect.x + rect.width, rect.y + rect.height),
        kGreen, 0.0f, 3.0f * scale());
  }
  DrawIcon(Icon::kController, rect.x + rect.width * 0.5f, rect.y + 110.0f,
           130.0f, kTextColor);
  auto write_centered = [&](float y, float size, ImU32 color,
                            std::string_view text) {
    const float width = TextWidth(size * scale(), text) / scale();
    WriteText(rect.x + (rect.width - width) * 0.5f, y, size, color, text);
  };
  write_centered(rect.y + 214.0f, 34.0f, kTextColor,
                 "Pick up a controller and press A");
  write_centered(rect.y + 268.0f, 20.0f, kQuietTextColor,
                 avatar ? "The Avatar Editor can't be used by hand."
                        : "A name can't be typed by hand.");
  if (pressed) {
    OnTile(kNeedsControllerGoOn);
  }

  DrawTile(kNeedsControllerBack, {kMargin, kTop, 300.0f, kHeight},
           {.icon = Icon::kBack, .label = "Back"});
  DrawFooter("Hold your hand over Back to go back");
}

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe
