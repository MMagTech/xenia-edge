/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// Started by dcwestra (https://github.com/dcwestra/xenia-edge); later work
// by MMagTech.

#include "xenia/kernel/nui/nui_identity.h"

#include <cstring>

#include "xenia/base/logging.h"
#include "xenia/base/memory.h"
#include "xenia/cpu/processor.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/nui/nui_data_store.h"
#include "xenia/kernel/xam/profile_manager.h"
#include "xenia/kernel/xam/xam_state.h"
#include "xenia/kernel/xthread.h"

namespace xe {
namespace kernel {
namespace nui {

namespace {
constexpr uint32_t kMessageEnroll = 0x0002C006;
constexpr uint32_t kMessageBindingsChanged = 0x0002C00F;
}  // namespace

NuiIdentity::NuiIdentity(KernelState* kernel_state)
    : kernel_state_(kernel_state) {}

NuiIdentity::~NuiIdentity() = default;

void NuiIdentity::SetHandler(uint32_t handler) {
  std::lock_guard<std::mutex> lock(mutex_);
  handler_ = handler;
}

void NuiIdentity::RequestEnrollment(uint32_t tracking_id, uint32_t user_index) {
  uint32_t handler;
  uint32_t slot;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    handler = handler_;
    if (!handler || !tracking_id) {
      XELOGW(
          "NUI identity: can't enroll tracking ID {:X} for user {} without "
          "{}",
          tracking_id, user_index, handler ? "a player" : "a title handler");
      return;
    }
    pending_tracking_id_ = tracking_id;
    pending_user_index_ = user_index;
    // As xam 17559 asks (0x8180EE18, 0x8180E9D8): into the slot already
    // bound to the profile, so their face is learned again where it is.
    // Else into the slot the system recognized them as, bound to them now
    // if it's nobody's; else into any free slot. Anyone else is bound only
    // when the title says which slot it enrolled them in: binding a guessed
    // slot first could take another player's.
    if (!FindSlot(user_index, slot)) {
      slot = kAnyFreeSlot;
      for (const MatchAnswer& answer : match_answers_) {
        uint32_t owner;
        if (answer.tracking_id == tracking_id && answer.answer < kSlotCount &&
            !FindUserIndex(answer.answer, owner)) {
          BindSlot(answer.answer, user_index);
          slot = answer.answer;
          break;
        }
      }
    }
  }
  XELOGI(
      "NUI identity: asking the title to enroll tracking ID {:X} for "
      "user {} in slot {:X}",
      tracking_id, user_index, slot);
  // {tracking ID, slot, flags}, with xam's flags 0x21: without 0x20 the
  // title ignores the slot and enrolls into one of its own choosing.
  CallHandler(handler, kMessageEnroll, {tracking_id, slot, 0x21});
}

void NuiIdentity::CallHandler(uint32_t handler, uint32_t message,
                              std::vector<uint32_t> words) {
  KernelState* kernel_state = kernel_state_;
  auto thread = object_ref<XHostThread>(new XHostThread(
      kernel_state, 64 * 1024, 0,
      [kernel_state, handler, message, words]() {
        Memory* memory = kernel_state->memory();
        uint32_t buffer = 0;
        if (!words.empty()) {
          buffer = memory->SystemHeapAlloc(uint32_t(words.size() * 4));
          auto* out = memory->TranslateVirtual<xe::be<uint32_t>*>(buffer);
          for (size_t i = 0; i < words.size(); ++i) {
            out[i] = words[i];
          }
        }
        uint64_t args[] = {message, buffer};
        const uint32_t result = uint32_t(kernel_state->processor()->Execute(
            XThread::GetCurrentThread()->thread_state(), handler, args,
            xe::countof(args)));
        XELOGI("NUI identity: the title's handler took {:08X}: {:08X}", message,
               result);
        // Refused (the player out of view, say), so no answer is coming.
        if (message == kMessageEnroll && int32_t(result) < 0) {
          kernel_state->nui_identity()->OnEnrollmentResult(
              result, words.empty() ? 0 : words[0], kSlotCount);
        }
        if (buffer) {
          memory->SystemHeapFree(buffer);
        }
        return 0;
      },
      kernel_state->GetSystemProcess()));
  thread->set_name("NUI Identity");
  thread->Create();
  std::lock_guard<std::mutex> lock(mutex_);
  request_thread_ = thread;
}

void NuiIdentity::WaitForEnrollment(std::chrono::milliseconds timeout) {
  std::unique_lock<std::mutex> lock(mutex_);
  if (!enrollment_answered_.wait_for(
          lock, timeout, [this]() { return pending_user_index_ == kNoUser; })) {
    XELOGW("NUI identity: the title didn't answer the enrollment in time");
  }
}

void NuiIdentity::OnEnrollmentResult(uint32_t result, uint32_t tracking_id,
                                     uint32_t slot) {
  uint32_t user_index;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    enrollment_answered_.notify_all();
    XELOGI(
        "NUI identity: enrollment of tracking ID {:X} finished: {:08X}, "
        "slot {}",
        tracking_id, result, slot);
    user_index = pending_user_index_;
    pending_user_index_ = kNoUser;
    if (user_index == kNoUser || int32_t(result) < 0 || slot >= kSlotCount) {
      return;
    }
    BindSlot(slot, user_index);
    pending_tracking_id_ = 0;
  }
  AnnounceBindings(user_index);
}

// As xam 17559 does (0x8180F7A8).
X_HRESULT NuiIdentity::OnProfileRecognized(uint32_t slot, uint64_t xuid) {
  if (slot >= kSlotCount || !xuid) {
    return X_E_INVALIDARG;
  }
  auto* profiles = kernel_state_->xam_state()->profile_manager();
  uint32_t user_index;
  if (GetUserIndex(slot, user_index)) {
    return X_E_UNEXPECTED;
  }
  user_index = profiles->GetUserIndexAssignedToProfile(xuid);
  if (user_index >= XUserMaxUserCount) {
    // Titles know a user signed in to Live by the online XUID.
    for (const auto& [offline_xuid, account] : *profiles->GetAccounts()) {
      if (account.IsLiveEnabled() && uint64_t(account.xuid_online) == xuid) {
        xuid = offline_xuid;
        break;
      }
    }
    profiles->Login(xuid);
    user_index = profiles->GetUserIndexAssignedToProfile(xuid);
    if (user_index >= XUserMaxUserCount) {
      XELOGW("NUI identity: can't sign in {:016X}, recognized in slot {}", xuid,
             slot);
      return X_E_FAIL;
    }
  }
  XELOGI("NUI identity: the title recognized {:016X}, user {}, in slot {}",
         xuid, user_index, slot);
  {
    std::lock_guard<std::mutex> lock(mutex_);
    uint32_t their_slot;
    if (FindSlot(user_index, their_slot)) {
      return X_E_SUCCESS;
    }
    BindSlot(slot, user_index);
  }
  AnnounceBindings(user_index, true);
  return X_E_SUCCESS;
}

void NuiIdentity::AnnounceBindings(uint32_t user_index,
                                   bool on_calling_thread) {
  uint32_t handler;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    handler = handler_;
  }
  // As xam 17559 does where a title's call changes a binding (0x816E2E30,
  // 0x8180DB38, 0x8180F280): the title's handler first, at once and on the
  // calling thread, so the identity runtime knows before the call returns,
  // then the notification. The console's Kinect ID setup clears a slot
  // straight after XamUserNuiUnbind, which its runtime refuses until it has
  // heard the slot is nobody's.
  if (on_calling_thread && handler && XThread::IsInThread()) {
    uint64_t args[] = {kMessageBindingsChanged, 0};
    const uint32_t result = uint32_t(kernel_state_->processor()->Execute(
        XThread::GetCurrentThread()->thread_state(), handler, args,
        xe::countof(args)));
    XELOGI("NUI identity: the title's handler took {:08X} at once: {:08X}",
           kMessageBindingsChanged, result);
    kernel_state_->BroadcastNotification(kXNotificationSystemNUIBindingChanged,
                                         user_index);
    return;
  }
  kernel_state_->BroadcastNotification(kXNotificationSystemNUIBindingChanged,
                                       user_index);
  if (handler) {
    CallHandler(handler, kMessageBindingsChanged, {});
  }
}

uint32_t NuiIdentity::TallyMatch(uint32_t tracking_id, uint32_t flags,
                                 uint32_t answer, uint32_t closest,
                                 bool& from_votes) {
  from_votes = false;
  // No player to count for.
  if (!tracking_id) {
    return answer;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  // An entry for the player, made the first time they're asked about, in a
  // free entry or else the one used longest ago.
  MatchTally* tally = &match_tallies_[0];
  for (MatchTally& entry : match_tallies_) {
    if (entry.tracking_id == tracking_id) {
      tally = &entry;
      break;
    }
    if (entry.last_used < tally->last_used) {
      tally = &entry;
    }
  }
  if (tally->tracking_id != tracking_id) {
    *tally = {};
    tally->tracking_id = tracking_id;
  }
  tally->last_used = ++match_tally_clock_;
  // Votes only count while xam can't tell: a clear answer goes straight
  // back, and spends the votes below.
  if (answer == kAnswerUndecided) {
    if (closest < kSlotCount) {
      if (!tally->active) {
        std::memset(tally->votes, 0, sizeof(tally->votes));
        tally->active = true;
      }
      ++tally->votes[closest];
    }
    // Done looking (the low three flags): the slot with the most votes, the
    // first of them if tied, or still can't tell without any.
    if ((flags & 7) == 7) {
      from_votes = true;
      uint16_t most = 0;
      for (uint32_t slot = 0; slot < kSlotCount; ++slot) {
        if (tally->votes[slot] > most) {
          most = tally->votes[slot];
          answer = slot;
        }
      }
    }
  }
  if (answer < kSlotCount) {
    tally->active = false;
  }
  return answer;
}

void NuiIdentity::OnMatchAnswered(uint32_t tracking_id, uint32_t answer) {
  std::lock_guard<std::mutex> lock(mutex_);
  for (MatchAnswer& entry : match_answers_) {
    if (entry.tracking_id == tracking_id) {
      entry.answer = answer;
      return;
    }
  }
  match_answers_[next_match_answer_] = {tracking_id, answer};
  next_match_answer_ = (next_match_answer_ + 1) % xe::countof(match_answers_);
}

void NuiIdentity::BindSlot(uint32_t slot, uint32_t user_index) {
  const auto* profile = kernel_state_->xam_state()->GetUserProfile(user_index);
  if (!profile || slot >= kSlotCount) {
    return;
  }
  LoadBindings();
  for (uint64_t& xuid : slot_xuids_) {
    if (xuid == profile->xuid()) {
      xuid = 0;
    }
  }
  slot_xuids_[slot] = profile->xuid();
  XELOGI("NUI identity: slot {} is now {:016X}", slot, profile->xuid());
  SaveBindings();
}

bool NuiIdentity::GetUserIndex(uint32_t slot, uint32_t& user_index_out) {
  std::lock_guard<std::mutex> lock(mutex_);
  return FindUserIndex(slot, user_index_out);
}

bool NuiIdentity::FindUserIndex(uint32_t slot, uint32_t& user_index_out) {
  LoadBindings();
  if (slot >= kSlotCount || !slot_xuids_[slot]) {
    return false;
  }
  const uint8_t user_index =
      kernel_state_->xam_state()
          ->profile_manager()
          ->GetUserIndexAssignedToProfile(slot_xuids_[slot]);
  if (user_index >= XUserMaxUserCount) {
    return false;
  }
  user_index_out = user_index;
  return true;
}

bool NuiIdentity::GetSlot(uint32_t user_index, uint32_t& slot_out) {
  std::lock_guard<std::mutex> lock(mutex_);
  return FindSlot(user_index, slot_out);
}

bool NuiIdentity::UnbindUser(uint32_t user_index) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    uint32_t slot;
    if (!FindSlot(user_index, slot)) {
      return false;
    }
    slot_xuids_[slot] = 0;
    XELOGI("NUI identity: slot {} is free again", slot);
    SaveBindings();
  }
  AnnounceBindings(user_index, true);
  return true;
}

bool NuiIdentity::FindSlot(uint32_t user_index, uint32_t& slot_out) {
  LoadBindings();
  const auto* profile = kernel_state_->xam_state()->GetUserProfile(user_index);
  if (!profile) {
    return false;
  }
  for (uint32_t slot = 0; slot < kSlotCount; ++slot) {
    if (slot_xuids_[slot] == profile->xuid()) {
      slot_out = slot;
      return true;
    }
  }
  return false;
}

void NuiIdentity::LoadBindings() {
  if (bindings_loaded_) {
    return;
  }
  bindings_loaded_ = true;
  uint64_t version;
  std::vector<uint8_t> data;
  if (!kernel_state_->nui_data_store()->Read(
          NuiDataStore::Kind::kSystem, "enrollment_profiles", version, data) ||
      data.size() < sizeof(slot_xuids_)) {
    return;
  }
  for (uint32_t slot = 0; slot < kSlotCount; ++slot) {
    slot_xuids_[slot] = xe::load_and_swap<uint64_t>(data.data() + slot * 8);
  }
}

void NuiIdentity::SaveBindings() {
  uint8_t data[sizeof(slot_xuids_)];
  for (uint32_t slot = 0; slot < kSlotCount; ++slot) {
    xe::store_and_swap<uint64_t>(data + slot * 8, slot_xuids_[slot]);
  }
  kernel_state_->nui_data_store()->Write(NuiDataStore::Kind::kSystem,
                                         "enrollment_profiles", 1, data,
                                         sizeof(data));
}

}  // namespace nui
}  // namespace kernel
}  // namespace xe
