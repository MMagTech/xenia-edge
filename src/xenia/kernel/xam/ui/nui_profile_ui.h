/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_UI_NUI_PROFILE_UI_H_
#define XENIA_KERNEL_XAM_UI_NUI_PROFILE_UI_H_

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "xenia/kernel/xam/ui/nui_panel_ui.h"

namespace xe {
namespace kernel {
namespace xam {

class UserProfile;

namespace ui {

// A player's profile: the way to their avatar, their games and their name. It
// only draws and takes the choice, and closes with it.
//
// The Avatar Editor takes only a controller, and so does typing. Those two
// tiles are there for a hand too, but lead it to a page that says so, which
// only a controller, a keyboard or the mouse goes on from.
class NuiProfileUI final : public NuiPanelUI {
 public:
  enum class Choice {
    kClose,
    kAvatar,
    kName,
    // Of chosen_title.
    kAchievements,
  };

  // with_avatar: whether the Avatar Editor can be started. back_from: the
  // choice the player comes back from, whose tile is marked, with the title for
  // kAchievements; kClose for none.
  NuiProfileUI(xe::ui::ImGuiDrawer* imgui_drawer,
               xe::hid::InputSystem* input_system, const UserProfile* profile,
               uint32_t gamerscore, bool with_avatar,
               Choice back_from = Choice::kClose, uint32_t back_from_title = 0);

  Choice choice() const { return choice_; }
  uint32_t chosen_title() const { return chosen_title_; }

 private:
  enum : int32_t {
    kBack,
    kAvatar,
    kGames,
    kName,
    kGamesBack,
    kGamesUp,
    kGamesDown,
    kNeedsControllerBack,
    kNeedsControllerGoOn,
    kFirstGame,
  };
  enum class Page { kProfile, kGames, kNeedsController };
  using Clock = std::chrono::steady_clock;

  struct Game {
    uint32_t title_id = 0;
    std::string name;
    std::string note;
    std::unique_ptr<xe::ui::ImmediateTexture> picture;
  };

  ~NuiProfileUI() override;

  void DrawPanel(ImGuiIO& io) override;
  void OnTile(int32_t id) override;
  void OnHandTile(int32_t id) override;
  // One page back, and closed from the first.
  void OnBack() override;

  std::string GetLogTitle() const override { return "Profile"; }
  std::string GetLogResult() const override;

  void DrawProfile();
  void DrawGames();
  void DrawNeedsController();

  void CloseWith(Choice choice);
  // To another page, with this tile marked.
  void GoTo(Page page, int32_t tile);
  // The controller has been used in the last seconds.
  bool IsControllerInUse();

  Page page_ = Page::kProfile;
  bool with_avatar_ = false;
  std::string gamertag_;
  std::string gamerscore_;
  std::string games_text_;
  std::string achievements_text_;
  std::unique_ptr<xe::ui::ImmediateTexture> picture_;
  // The one played last first.
  std::vector<Game> games_;
  size_t first_shown_ = 0;

  // What the page that asks for a controller goes on to.
  Choice waiting_choice_ = Choice::kClose;
  Choice choice_ = Choice::kClose;
  uint32_t chosen_title_ = 0;
  Clock::time_point controller_used_;
};

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_UI_NUI_PROFILE_UI_H_
