/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_UI_NUI_FRIENDS_UI_H_
#define XENIA_KERNEL_XAM_UI_NUI_FRIENDS_UI_H_

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "xenia/kernel/xam/live_friends.h"
#include "xenia/kernel/xam/ui/nui_panel_ui.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

// The friends list: who is there and what they play, and what can be done about
// the one selected in the tiles beside the list.
class NuiFriendsUI final : public NuiPanelUI {
 public:
  // user_index: who it is for, else anyone signed in to Live.
  NuiFriendsUI(xe::ui::ImGuiDrawer* imgui_drawer,
               xe::hid::InputSystem* input_system, const LiveFriends* friends,
               uint32_t user_index);

  // Closed by going to a friend's game.
  bool joins() const { return joins_; }

 private:
  enum : int32_t {
    kBack,
    kAccept,
    kDecline,
    kJoin,
    kInvite,
    kFirstFriend = 100,
  };
  struct Action {
    int32_t id;
    Icon icon;
    std::string label;
    // Whether the list closes after it.
    std::function<bool()> act;
  };

  ~NuiFriendsUI() override = default;

  void DrawPanel(ImGuiIO& io) override;
  void OnTile(int32_t id) override;

  std::string GetLogTitle() const override { return "Friends"; }

  const std::string& TitleName(uint32_t title_id);
  ListRow GetRow(const LiveFriend& entry);
  std::vector<Action> GetActions(const LiveFriend& entry, uint32_t user) const;

  const LiveFriends* friends_;
  const uint32_t user_index_;
  std::map<uint32_t, std::string> title_names_;
  // The one the tiles are for.
  uint64_t selected_ = 0;
  std::vector<Action> actions_;
  bool joins_ = false;
};

// Picks who user user_index invites to the session they are in, starting with
// recipients.
class NuiInviteUI final : public NuiPanelUI {
 public:
  NuiInviteUI(xe::ui::ImGuiDrawer* imgui_drawer,
              xe::hid::InputSystem* input_system, const LiveFriends* friends,
              uint32_t user_index, const std::vector<uint64_t>& recipients,
              std::u16string text);

 private:
  enum : int32_t { kBack, kSend, kFirstFriend = 100 };

  ~NuiInviteUI() override = default;

  void DrawPanel(ImGuiIO& io) override;
  void OnTile(int32_t id) override;

  std::string GetLogTitle() const override { return "Invite friends"; }

  const LiveFriends* friends_;
  const uint32_t user_index_;
  // Those there as of this frame.
  std::vector<LiveFriend> online_;
  std::set<uint64_t> chosen_;
  const std::u16string text_;
};

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_UI_NUI_FRIENDS_UI_H_
