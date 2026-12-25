/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/ui/nui_friends_ui.h"

#include <algorithm>

#include "third_party/fmt/include/fmt/format.h"
#include "xenia/base/string.h"
#include "xenia/emulator.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/xam/ui/friends_ui.h"
#include "xenia/kernel/xam/xam_live.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

NuiFriendsUI::NuiFriendsUI(xe::ui::ImGuiDrawer* imgui_drawer,
                           xe::hid::InputSystem* input_system,
                           const LiveFriends* friends, uint32_t user_index)
    : NuiPanelUI(imgui_drawer, input_system, kWideSize),
      friends_(friends),
      user_index_(user_index) {}

const std::string& NuiFriendsUI::TitleName(uint32_t title_id) {
  auto [found, added] = title_names_.try_emplace(title_id);
  if (added) {
    found->second = FriendTitleName(title_id);
  }
  return found->second;
}

NuiPanelUI::ListRow NuiFriendsUI::GetRow(const LiveFriend& entry) {
  const uint32_t state = entry.state;
  ListRow row;
  row.icon = Icon::kPerson;
  row.label = entry.gamertag;
  row.quiet = !(state & kFriendOnline);
  row.lit = entry.xuid == selected_;
  if (state & kFriendReceivedInvite) {
    row.note = "Invited you to play " + TitleName(entry.invite_game_title_id);
    row.state = "Invitation";
    return row;
  }
  if (row.quiet) {
    row.state = "Offline";
    return row;
  }
  row.note = "Playing " + TitleName(entry.game_title_id);
  if (!entry.rich_presence.empty()) {
    row.note += ": " + xe::to_utf8(entry.rich_presence);
  }
  row.state = state & kFriendSentInvite       ? "Invite sent"
              : state & kFriendInviteAccepted ? "Accepted your invite"
              : state & kFriendInviteRejected ? "Declined your invite"
              : state & (kFriendJoinable | kFriendJoinableFriendsOnly)
                  ? "Can join"
                  : "";
  return row;
}

std::vector<NuiFriendsUI::Action> NuiFriendsUI::GetActions(
    const LiveFriend& entry, uint32_t user) const {
  auto* state = kernel_state();
  std::vector<Action> actions;
  if (!state || user == XUserIndexNone) {
    return actions;
  }
  const uint64_t xuid = entry.xuid;
  const bool online = entry.state & kFriendOnline;
  if (entry.state & kFriendReceivedInvite) {
    actions.push_back({kAccept, Icon::kCheck, "Accept", [state, user, xuid]() {
                         return AnswerInvite(state, user, xuid, true);
                       }});
    actions.push_back(
        {kDecline, Icon::kClose, "Decline", [state, user, xuid]() {
           AnswerInvite(state, user, xuid, false);
           return false;
         }});
  } else if (online &&
             entry.state & (kFriendJoinable | kFriendJoinableFriendsOnly) &&
             entry.game_title_id == state->emulator()->game_title_id() &&
             !entry.session_info.empty()) {
    actions.push_back({kJoin, Icon::kPlay, "Join", [state, user, xuid]() {
                         return JoinFriend(state, user, xuid);
                       }});
  }
  // Not again while an invite stands, nor to someone already there.
  const auto inviting = InvitingSession(state, user);
  if (online && inviting && entry.session != *inviting &&
      !(entry.state & (kFriendSentInvite | kFriendInviteAccepted))) {
    actions.push_back({kInvite, Icon::kSend, "Invite", [state, user, xuid]() {
                         SendInvites(state, user, std::span(&xuid, 1), {});
                         return false;
                       }});
  }
  return actions;
}

void NuiFriendsUI::OnTile(int32_t id) {
  if (IsClosing()) {
    return;
  }
  if (id == kBack) {
    ClosePanel();
    return;
  }
  if (id >= kFirstFriend) {
    // On to what can be done about them.
    StartFromTile(actions_.empty() ? kBack : actions_.front().id, false);
    return;
  }
  const auto action = std::ranges::find(actions_, id, &Action::id);
  if (action == actions_.end()) {
    return;
  }
  if (action->act()) {
    joins_ = true;
    ClosePanel();
  } else {
    StartFromTile(kFirstFriend, false);
  }
}

void NuiFriendsUI::DrawPanel(ImGuiIO& io) {
  auto* state = kernel_state();
  const auto friends = friends_->List(state ? state->title_id() : 0);
  const uint32_t user = GuideUser(user_index_);
  DrawTitle("Friends");
  const auto online = std::ranges::count_if(
      friends, [](const auto& entry) { return entry.state & kFriendOnline; });
  WriteText(kMargin, 32.0f, 24.0f, kTextColor,
            fmt::format("{} online", online));

  // The one in the list with the focus, or that had it last.
  const LiveFriend* selected = nullptr;
  for (size_t i = 0; i < friends.size(); ++i) {
    if (IsSelected(kFirstFriend + int32_t(i))) {
      selected = &friends[i];
    }
  }
  if (!selected) {
    const auto it = std::ranges::find(friends, selected_, &LiveFriend::xuid);
    selected = it != friends.end() ? &*it : nullptr;
  }
  selected_ = selected ? selected->xuid : 0;
  actions_ = selected ? GetActions(*selected, user) : std::vector<Action>();

  const Rect place = ListPlace();
  std::vector<ListRow> rows;
  for (const LiveFriend& entry : friends) {
    rows.push_back(GetRow(entry));
  }
  DrawList(io, place, rows, kFirstFriend);
  if (friends.empty()) {
    WriteTextWrapped(place.x + 24.0f, place.y + 24.0f, place.width - 48.0f,
                     22.0f, kQuietTextColor,
                     "No friends yet. Players on the same network show up here "
                     "once they sign in to a profile with Xbox Live on.");
  }
  // One of them may close the list or take the others away.
  const std::vector<Action> actions = actions_;
  const size_t count = std::max<size_t>(actions.size() + 1, 2);
  for (size_t i = 0; i < actions.size(); ++i) {
    DrawTile(actions[i].id, SideTile(i, count),
             {.icon = actions[i].icon, .label = actions[i].label});
  }
  DrawTile(kBack, SideTile(count - 1, count),
           {.icon = Icon::kBack, .label = "Back"});
  DrawFooter({});
}

NuiInviteUI::NuiInviteUI(xe::ui::ImGuiDrawer* imgui_drawer,
                         xe::hid::InputSystem* input_system,
                         const LiveFriends* friends, uint32_t user_index,
                         const std::vector<uint64_t>& recipients,
                         std::u16string text)
    : NuiPanelUI(imgui_drawer, input_system, kWideSize),
      friends_(friends),
      user_index_(user_index),
      chosen_(recipients.begin(), recipients.end()),
      text_(std::move(text)) {}

void NuiInviteUI::OnTile(int32_t id) {
  if (IsClosing()) {
    return;
  }
  if (id == kSend) {
    // Only those still there to get it.
    std::vector<uint64_t> xuids;
    for (const LiveFriend& entry : online_) {
      if (chosen_.contains(entry.xuid)) {
        xuids.push_back(entry.xuid);
      }
    }
    if (auto* state = kernel_state()) {
      SendInvites(state, GuideUser(user_index_), xuids, text_);
    }
    ClosePanel();
  } else if (id == kBack) {
    ClosePanel();
  } else if (id >= kFirstFriend && size_t(id - kFirstFriend) < online_.size()) {
    const uint64_t xuid = online_[size_t(id - kFirstFriend)].xuid;
    if (!chosen_.erase(xuid)) {
      chosen_.insert(xuid);
    }
  }
}

void NuiInviteUI::DrawPanel(ImGuiIO& io) {
  auto* state = kernel_state();
  online_ = friends_->List(state ? state->title_id() : 0);
  std::erase_if(online_, [](const LiveFriend& entry) {
    return !(entry.state & kFriendOnline);
  });

  DrawTitle("Invite friends");
  constexpr float kHeadingWidth = 660.0f;
  WriteText(kMargin, 26.0f, 24.0f, kTextColor,
            Shortened(state ? state->emulator()->title_name() : "", 24.0f,
                      kHeadingWidth));
  WriteText(kMargin, 58.0f, 18.0f, kQuietTextColor,
            Shortened(xe::to_utf8(text_), 18.0f, kHeadingWidth));

  const Rect place = ListPlace();
  std::vector<ListRow> rows;
  bool any_chosen = false;
  for (const LiveFriend& entry : online_) {
    const bool chosen = chosen_.contains(entry.xuid);
    any_chosen |= chosen;
    ListRow& row = rows.emplace_back();
    row.icon = chosen ? Icon::kCheck : Icon::kPerson;
    row.label = entry.gamertag;
    row.note = chosen ? "Picked" : "";
    row.state = entry.state & kFriendSentInvite ? "Invite sent" : "";
  }
  DrawList(io, place, rows, kFirstFriend);
  if (rows.empty()) {
    WriteTextWrapped(place.x + 24.0f, place.y + 24.0f, place.width - 48.0f,
                     22.0f, kQuietTextColor,
                     "Nobody on the network can be invited right now.");
  }
  if (any_chosen) {
    DrawTile(kSend, SideTile(0, 2),
             {.icon = Icon::kSend, .label = "Send invite"});
  }
  DrawTile(kBack, SideTile(1, 2), {.icon = Icon::kBack, .label = "Back"});
  DrawFooter({});
}

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe
