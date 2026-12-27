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
#include <memory>
#include <thread>
#include <utility>

#include "xenia/base/logging.h"
#include "xenia/base/memory.h"
#include "xenia/cpu/processor.h"
#include "xenia/emulator.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/nui/nui_hud.h"
#include "xenia/kernel/xam/profile_manager.h"
#include "xenia/kernel/xam/xam_state.h"
#include "xenia/kernel/xthread.h"

namespace xe {
namespace kernel {
namespace nui {

namespace {
constexpr uint32_t kMessageEnrolled = 0x0002C003;
constexpr uint32_t kMessageIdentified = 0x0002C004;
constexpr uint32_t kMessageEnroll = 0x0002C006;
constexpr uint32_t kMessageIdentify = 0x0002C007;
constexpr uint32_t kMessageAbort = 0x0002C00E;
constexpr uint32_t kMessageBindingsChanged = 0x0002C00F;
// What a title answers when it doesn't track the player any more.
constexpr uint32_t kResultNotTracked = 0x83010008;

// The profile each slot is tied to, or 0, and the user number it was signed in
// at when the tie was made. Kept for as long as the emulator runs, as the
// console keeps them until it's switched off: the kernel state, and the
// NuiIdentity with it, is made anew for every title that is started. With a
// mutex of their own for the same reason.
struct SlotTies {
  std::mutex mutex;
  uint64_t xuids[NuiIdentity::kSlotCount] = {};
  uint32_t user_indices[NuiIdentity::kSlotCount] = {};
};
SlotTies slot_ties;
}  // namespace

NuiIdentity::NuiIdentity(KernelState* kernel_state)
    : kernel_state_(kernel_state) {
  // Once, and through the emulator: it outlives the kernel state, and tells
  // of the profiles each new one signed in as it started.
  static std::once_flag listening;
  Emulator* emulator = kernel_state->emulator();
  std::call_once(listening, [emulator]() {
    emulator->on_signin_changed.AddListener([emulator]() {
      if (KernelState* current = emulator->kernel_state()) {
        current->nui_identity()->OnSignInChanged();
      }
    });
  });
}

NuiIdentity::~NuiIdentity() = default;

void NuiIdentity::Shutdown() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_ = true;
  }
  faces_saved_changed_.notify_all();
  changed_.notify_all();
  // A thread of ours may be in the title's handler: it gets the time the
  // microphones' worker gets.
  for (int i = 0; i < 200 && threads_running_; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
}

void NuiIdentity::SetHandler(uint32_t handler) {
  bool first;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    first = !handler_ && handler;
    handler_ = handler;
  }
  // As xam 17559 does (0x8180FA80): a title that registers a handler where
  // there was none is told at once to read who holds which slot. Slots may be
  // held from before it started.
  if (first && XThread::IsInThread()) {
    uint64_t args[] = {kMessageBindingsChanged, 0};
    const uint32_t result = uint32_t(kernel_state_->processor()->Execute(
        XThread::GetCurrentThread()->thread_state(), handler, args,
        xe::countof(args)));
    XELOGI("NUI identity: the title's new handler took {:08X}: {:08X}",
           kMessageBindingsChanged, result);
  }
}

void NuiIdentity::RequestSignIn(uint32_t tracking_id, uint32_t user_index,
                                uint32_t release_user_index) {
  std::lock_guard<std::mutex> lock(mutex_);
  sign_in_request_ = {tracking_id, user_index, release_user_index};
}

void NuiIdentity::RunSignIn() {
  SignInRequest request;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    request = std::exchange(sign_in_request_, {});
    if (stopping_ || request.user_index == XUserIndexAny) {
      return;
    }
    // Shutdown waits for this.
    ++threads_running_;
  }
  SignIn(request.tracking_id, request.user_index, request.release_user_index);
  --threads_running_;
}

// As xam 17559 does once a profile is picked on its sign-in screen
// (XamNuiIdentityEnrollForSignIn, 0x8180F0A8, which runs 0x8180EFD0 and then
// 0x8180EE18).
void NuiIdentity::SignIn(uint32_t tracking_id, uint32_t user_index,
                         uint32_t release_user_index) {
  // xam's own times (0x8180E2B0).
  constexpr auto kIdentifyTimeout = std::chrono::seconds(5);
  constexpr auto kEnrollTimeout = std::chrono::seconds(20);
  // One player after the other: a title is asked one thing at a time.
  std::lock_guard<std::mutex> sign_in_lock(sign_in_mutex_);
  NuiHud* hud = kernel_state_->nui_hud();

  // Where the title has them already: it learns a new face by itself while the
  // sign-in is up.
  uint32_t index = kIndexNotLooked;
  if (!hud->GetEnrollmentIndex(tracking_id, index) && hud->frame_count()) {
    XELOGW("NUI identity: tracking ID {:X} is gone, not signed in",
           tracking_id);
    index = kAnswerNobody;
    tracking_id = 0;
  }

  // Ours: the slot of who had the profile by mistake becomes this player's in
  // one go, if it is the one they are in. Were it nobody's in between, the
  // title would throw the face away.
  uint32_t slot;
  uint32_t released_slot = kSlotCount;
  if (release_user_index != XUserIndexAny) {
    std::scoped_lock lock(mutex_, slot_ties.mutex);
    if (FindSlot(release_user_index, released_slot)) {
      slot_ties.xuids[released_slot] = 0;
    }
  }
  const bool handed_over = tracking_id && released_slot < kSlotCount &&
                           released_slot == index && !GetSlot(user_index, slot);
  if (released_slot < kSlotCount && !handed_over) {
    XELOGI("NUI identity: slot {} is free again", released_slot);
    AnnounceBindings({release_user_index}, Announce::kAndWait);
  }
  if (!tracking_id) {
    return;
  }
  {
    // Without Kinect ID the title has no slots, whatever its frames say.
    std::lock_guard<std::mutex> lock(mutex_);
    if (!handler_) {
      return;
    }
  }

  const bool has_slot = GetSlot(user_index, slot);
  if (!has_slot) {
    if (index == kIndexNotLooked) {
      uint32_t identified;
      const uint32_t result = Ask(kMessageIdentify, tracking_id, {tracking_id},
                                  kIdentifyTimeout, identified);
      if (result == kResultNotTracked) {
        return;
      }
      if (int32_t(result) >= 0) {
        index = identified;
      }
    }
    // A slot that is nobody's is theirs as it is. Enrolled again, their face
    // would be in two slots, and the title couldn't tell which of them they are
    // the next time it finds them.
    uint32_t owner;
    if (index < kSlotCount && !GetUserIndex(index, owner)) {
      XELOGI("NUI identity: tracking ID {:X} is in slot {} already",
             tracking_id, index);
      {
        std::scoped_lock lock(mutex_, slot_ties.mutex);
        BindSlot(index, user_index);
      }
      if (handed_over) {
        AnnounceBindings({release_user_index, user_index}, Announce::kAndWait,
                         tracking_id);
      } else {
        AnnounceBindings({user_index}, Announce::kAndWait, tracking_id);
      }
      return;
    }
    slot = kAnyFreeSlot;
  }

  XELOGI(
      "NUI identity: asking the title to enroll tracking ID {:X} for user {} "
      "in slot {:X}",
      tracking_id, user_index, slot);
  // {tracking ID, slot, flags}, with xam's flags 0x21: without 0x20 the
  // title ignores the slot and enrolls into one of its own choosing.
  uint32_t enrolled;
  const uint32_t result =
      Ask(kMessageEnroll, tracking_id, {tracking_id, slot, 0x21},
          kEnrollTimeout, enrolled);
  if (int32_t(result) < 0 || enrolled >= kSlotCount) {
    return;
  }
  {
    std::scoped_lock lock(mutex_, slot_ties.mutex);
    BindSlot(enrolled, user_index);
  }
  AnnounceBindings({user_index}, Announce::kAndWait, tracking_id);
}

uint32_t NuiIdentity::Ask(uint32_t message, uint32_t tracking_id,
                          std::vector<uint32_t> words,
                          std::chrono::milliseconds timeout,
                          uint32_t& slot_out) {
  constexpr auto kAbortTimeout = std::chrono::milliseconds(500);
  slot_out = kSlotCount;
  std::unique_lock<std::mutex> lock(mutex_);
  const uint32_t handler = handler_;
  if (stopping_ || !handler) {
    return X_E_UNEXPECTED;
  }
  question_ = {
      message == kMessageEnroll ? kMessageEnrolled : kMessageIdentified,
      tracking_id, X_E_UNEXPECTED, kSlotCount};
  lock.unlock();
  CallHandler(handler, message, std::move(words));
  lock.lock();
  const auto answered = [this]() {
    return stopping_ || !question_.answer_message;
  };
  if (!changed_.wait_for(lock, timeout, answered)) {
    // As xam does (0x8180E838): the title is told to give up, and gets half a
    // second more to say so.
    XELOGW("NUI identity: the title didn't answer {:08X} in time", message);
    lock.unlock();
    CallHandler(handler, kMessageAbort, {tracking_id});
    lock.lock();
    changed_.wait_for(lock, kAbortTimeout, answered);
  }
  question_.answer_message = 0;
  slot_out = question_.slot;
  return question_.result;
}

void NuiIdentity::CallHandler(uint32_t handler, uint32_t message,
                              std::vector<uint32_t> words) {
  KernelState* kernel_state = kernel_state_;
  RunOnOwnThread([kernel_state, handler, message, words]() {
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
    if ((message == kMessageEnroll || message == kMessageIdentify) &&
        int32_t(result) < 0) {
      kernel_state->nui_identity()->OnAnswer(
          message == kMessageEnroll ? kMessageEnrolled : kMessageIdentified,
          result, words[0], kSlotCount);
    }
    if (buffer) {
      memory->SystemHeapFree(buffer);
    }
  });
}

void NuiIdentity::RunOnOwnThread(std::function<void()> work) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    // The title is going: nothing more is asked of it.
    if (stopping_) {
      return;
    }
    ++threads_running_;
  }
  auto thread = object_ref<XHostThread>(new XHostThread(
      kernel_state_, 64 * 1024, 0,
      [this, work = std::move(work)]() {
        work();
        --threads_running_;
        return 0;
      },
      kernel_state_->GetSystemProcess()));
  thread->set_name("NUI Identity");
  if (XFAILED(thread->Create())) {
    --threads_running_;
    return;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  request_thread_ = thread;
}

void NuiIdentity::RunAndWait(std::function<void()> work) {
  // A title that holds on to the call is left to it.
  constexpr auto kTimeout = std::chrono::seconds(5);
  auto done = std::make_shared<bool>(false);
  RunOnOwnThread([this, work = std::move(work), done]() {
    work();
    {
      std::lock_guard<std::mutex> lock(mutex_);
      *done = true;
    }
    changed_.notify_all();
  });
  std::unique_lock<std::mutex> lock(mutex_);
  changed_.wait_for(lock, kTimeout, [&]() { return stopping_ || *done; });
}

void NuiIdentity::OnFacesSaved() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    ++faces_saved_;
  }
  faces_saved_changed_.notify_all();
}

uint32_t NuiIdentity::faces_saved() {
  std::lock_guard<std::mutex> lock(mutex_);
  return faces_saved_;
}

bool NuiIdentity::SignInOnceLearned(uint32_t tracking_id, uint32_t user_index,
                                    uint32_t faces_saved_before) {
  // A guess, about what a player takes to choose their name on the sign-in
  // screen. A title that learns no face isn't kept waiting longer.
  constexpr auto kLearningTimeout = std::chrono::seconds(4);
  std::unique_lock<std::mutex> lock(mutex_);
  if (stopping_) {
    return false;
  }
  // Shutdown waits for this.
  ++threads_running_;
  const bool learned = faces_saved_changed_.wait_for(
      lock, kLearningTimeout,
      [&]() { return stopping_ || faces_saved_ != faces_saved_before; });
  if (!stopping_) {
    lock.unlock();
    XELOGI("NUI identity: the title {} tracking ID {:X}",
           learned ? "has learned the face of" : "saved no face for",
           tracking_id);
    if (learned) {
      // The slot it learned them in comes with its next frame. The one it may
      // be handing over now can be from before.
      NuiHud* hud = kernel_state_->nui_hud();
      const uint32_t frame = hud->frame_count();
      uint32_t index;
      for (int waited = 0;
           waited < 500 && (hud->frame_count() - frame < 2 ||
                            (hud->GetEnrollmentIndex(tracking_id, index) &&
                             index == kIndexLooking));
           waited += 10) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
    }
    SignIn(tracking_id, user_index, XUserIndexAny);
    lock.lock();
  }
  const bool going = stopping_;
  lock.unlock();
  --threads_running_;
  return !going;
}

void NuiIdentity::OnAnswer(uint32_t message, uint32_t result,
                           uint32_t tracking_id, uint32_t slot) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    XELOGI("NUI identity: {} of tracking ID {:X} finished: {:08X}, slot {:X}",
           message == kMessageEnrolled ? "enrollment" : "identification",
           tracking_id, result, slot);
    if (question_.answer_message != message ||
        question_.tracking_id != tracking_id) {
      return;
    }
    question_ = {0, tracking_id, result, slot};
  }
  changed_.notify_all();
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
    std::scoped_lock lock(mutex_, slot_ties.mutex);
    uint32_t their_slot;
    if (FindSlot(user_index, their_slot)) {
      return X_E_SUCCESS;
    }
    BindSlot(slot, user_index);
  }
  AnnounceBindings({user_index}, Announce::kOnCallingThread);
  return X_E_SUCCESS;
}

void NuiIdentity::AnnounceBindings(std::vector<uint32_t> user_indices,
                                   Announce how, uint32_t tracking_id) {
  uint32_t handler;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    handler = handler_;
  }
  // As xam 17559 does (0x816E2E30, 0x8180DB38, 0x8180F280): the title's
  // handler first, with the user number, and the notification once it has
  // returned, so a title that hears the notification finds its identity
  // runtime already told. One user after the other.
  const bool at_once =
      how == Announce::kOnCallingThread && XThread::IsInThread();
  KernelState* kernel_state = kernel_state_;
  auto announce = [this, kernel_state, handler, user_indices, at_once,
                   tracking_id]() {
    for (uint32_t user_index : user_indices) {
      if (handler) {
        uint64_t args[] = {kMessageBindingsChanged, user_index};
        const uint32_t result = uint32_t(kernel_state->processor()->Execute(
            XThread::GetCurrentThread()->thread_state(), handler, args,
            xe::countof(args)));
        XELOGI("NUI identity: the title's handler took {:08X}{}: {:08X}",
               kMessageBindingsChanged, at_once ? " at once" : "", result);
        // Ours. The notification says whose slot it is, and only the title's
        // next frames say which player that is. In between 58410B79 can leave
        // its title screen, if a hand is moving, and go wrong for having no
        // player (0x82695A98 finds none, 0x827365B0 reads from 0). On a console
        // the sign-in screen should still be in front then, which is a guess.
        if (tracking_id && user_index == user_indices.back()) {
          WaitForUserInFrames(tracking_id, user_index);
        }
      }
      kernel_state->BroadcastNotification(kXNotificationSystemNUIBindingChanged,
                                          user_index);
    }
  };
  // Where a title's own call changes a binding: at once and on the calling
  // thread, so the identity runtime knows before the call returns. The
  // console's Kinect ID setup clears a slot straight after XamUserNuiUnbind,
  // which its runtime refuses until it has heard the slot is nobody's. With
  // no handler there's no guest code to run, so that needs no thread either.
  if (at_once || !handler) {
    announce();
    return;
  }
  if (how == Announce::kAndWait) {
    RunAndWait(std::move(announce));
    return;
  }
  RunOnOwnThread(std::move(announce));
}

void NuiIdentity::WaitForUserInFrames(uint32_t tracking_id,
                                      uint32_t user_index) {
  // A guess: many times what it takes. A title that never says it, or a player
  // who walks off, isn't waited for longer.
  constexpr int kTimeoutMillis = 500;
  constexpr uint32_t kMoreFrames = 2;
  NuiHud* hud = kernel_state_->nui_hud();
  const uint32_t first_frame = hud->frame_count();
  uint32_t seen_at = 0;
  bool seen = false;
  for (int waited = 0; waited < kTimeoutMillis; waited += 5) {
    const uint32_t frame = hud->frame_count();
    uint32_t frame_user;
    if (!seen && frame != first_frame) {
      if (!hud->GetUserIndex(tracking_id, frame_user)) {
        return;
      }
      if (frame_user == user_index) {
        seen = true;
        seen_at = frame;
      }
    }
    if (seen && frame - seen_at >= kMoreFrames) {
      return;
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (stopping_) {
        return;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  XELOGW(
      "NUI identity: the title's frames don't have tracking ID {:X} as user "
      "{}",
      tracking_id, user_index);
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
  for (uint64_t& xuid : slot_ties.xuids) {
    if (xuid == profile->xuid()) {
      xuid = 0;
    }
  }
  slot_ties.xuids[slot] = profile->xuid();
  slot_ties.user_indices[slot] = user_index;
  XELOGI("NUI identity: slot {} is now {:016X}", slot, profile->xuid());
}

bool NuiIdentity::GetUserIndex(uint32_t slot, uint32_t& user_index_out) {
  std::scoped_lock lock(mutex_, slot_ties.mutex);
  return FindUserIndex(slot, user_index_out);
}

bool NuiIdentity::FindUserIndex(uint32_t slot, uint32_t& user_index_out) {
  if (slot >= kSlotCount || !slot_ties.xuids[slot]) {
    return false;
  }
  const uint8_t user_index =
      kernel_state_->xam_state()
          ->profile_manager()
          ->GetUserIndexAssignedToProfile(slot_ties.xuids[slot]);
  if (user_index >= XUserMaxUserCount) {
    return false;
  }
  user_index_out = user_index;
  return true;
}

bool NuiIdentity::GetPlayerUserIndex(uint32_t tracking_id,
                                     uint32_t& user_index_out) {
  if (!tracking_id) {
    return false;
  }
  std::scoped_lock lock(mutex_, slot_ties.mutex);
  for (const MatchAnswer& answer : match_answers_) {
    if (answer.tracking_id == tracking_id && answer.answer < kSlotCount) {
      return FindUserIndex(answer.answer, user_index_out);
    }
  }
  return false;
}

bool NuiIdentity::GetSlot(uint32_t user_index, uint32_t& slot_out) {
  std::scoped_lock lock(mutex_, slot_ties.mutex);
  return FindSlot(user_index, slot_out);
}

bool NuiIdentity::UnbindUser(uint32_t user_index) {
  {
    std::scoped_lock lock(mutex_, slot_ties.mutex);
    uint32_t slot;
    if (!FindSlot(user_index, slot)) {
      return false;
    }
    slot_ties.xuids[slot] = 0;
    XELOGI("NUI identity: slot {} is free again", slot);
  }
  AnnounceBindings({user_index}, Announce::kOnCallingThread);
  return true;
}

void NuiIdentity::OnSignInChanged() {
  // xam 17559 keeps a slot with the user number, and lets go of it when
  // nobody is signed in at that number any more (0x816DFFA0, 0x816DCAB0),
  // telling titles as for any other change. Here a slot is kept with the
  // profile, and let go of when that profile is no longer signed in at the
  // number: one put at another number, or replaced at its own, starts again
  // as after a sign-out.
  std::vector<uint32_t> freed;
  {
    std::scoped_lock lock(mutex_, slot_ties.mutex);
    for (uint32_t slot = 0; slot < kSlotCount; ++slot) {
      if (!slot_ties.xuids[slot]) {
        continue;
      }
      const uint32_t user_index =
          kernel_state_->xam_state()
              ->profile_manager()
              ->GetUserIndexAssignedToProfile(slot_ties.xuids[slot]);
      if (user_index == slot_ties.user_indices[slot]) {
        continue;
      }
      XELOGI(
          "NUI identity: {:016X} is no longer user {}, slot {} is free again",
          slot_ties.xuids[slot], slot_ties.user_indices[slot], slot);
      slot_ties.xuids[slot] = 0;
      freed.push_back(slot_ties.user_indices[slot]);
    }
  }
  if (!freed.empty()) {
    AnnounceBindings(std::move(freed));
  }
}

bool NuiIdentity::FindSlot(uint32_t user_index, uint32_t& slot_out) {
  const auto* profile = kernel_state_->xam_state()->GetUserProfile(user_index);
  if (!profile) {
    return false;
  }
  for (uint32_t slot = 0; slot < kSlotCount; ++slot) {
    if (slot_ties.xuids[slot] == profile->xuid()) {
      slot_out = slot;
      return true;
    }
  }
  return false;
}

}  // namespace nui
}  // namespace kernel
}  // namespace xe
