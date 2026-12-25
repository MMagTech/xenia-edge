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

#ifndef XENIA_KERNEL_NUI_NUI_IDENTITY_H_
#define XENIA_KERNEL_NUI_NUI_IDENTITY_H_

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

#include "xenia/kernel/xobject.h"
#include "xenia/xbox.h"

namespace xe {
namespace kernel {

class KernelState;
class XHostThread;

namespace nui {

// The system's side of Kinect ID. A Kinect title's identity runtime
// recognizes players itself, in eight enrollment slots it fills from the
// profiles' biometric data, and registers a handler (message 0x2C009) for what
// the system asks of it. Signing a Kinect player in asks it to enroll them for
// the profile (0x2C006); it answers with the slot it enrolled them in
// (0x2C003). And when it finds someone it enrolled by itself to have the face
// saved with a profile, it says so (0x2C001), and the system signs them in. So
// the system knows which slot is whose, and tells titles when that changes.
//
// Which slot is whose is kept in memory only, as xam 17559 keeps it (its user
// records at 0x81AA3D90, set at 0x816DAD28): nobody holds a slot when the
// console starts, a profile that signs out lets go of its slot, and slots stay
// held from one title to the next. A title compares a player with the face
// saved with a profile only while that profile holds no slot, so a slot
// carried over from an earlier start would keep the saved face from ever
// being looked at.
class NuiIdentity {
 public:
  static constexpr uint32_t kSlotCount = 8;
  // What xam answers "who is this?" (0x2C00D) with when it isn't a slot:
  // someone it doesn't know, or can't tell yet.
  static constexpr uint32_t kAnswerNobody = 0xFFFFFFFE;
  static constexpr uint32_t kAnswerUndecided = 0xFFFFFFFD;
  // The slot to ask a title to enroll a player in when it may pick any
  // free one.
  static constexpr uint32_t kAnyFreeSlot = 0xFFFFFFFE;

  explicit NuiIdentity(KernelState* kernel_state);
  ~NuiIdentity();

  // Before the title goes: nothing more is asked of it, and a call into it
  // that is under way gets a moment to return.
  void Shutdown();

  // The title's handler for identity messages, or 0 for none. A first one is
  // called at once with 0x2C00F, to read who holds which slot.
  void SetHandler(uint32_t handler);
  // Asks the title to enroll the player with the tracking ID for the profile
  // signed in as user_index.
  void RequestEnrollment(uint32_t tracking_id, uint32_t user_index);
  // xam's votes for a tracked player it can't tell yet: while the answer to
  // "who is this?" (0x2C00D) is kAnswerUndecided, the closest slot gets a
  // vote, and once the title's flags say it's done looking the slot with
  // the most votes is the answer. Returns the answer, and whether it came
  // from the votes.
  uint32_t TallyMatch(uint32_t tracking_id, uint32_t flags, uint32_t answer,
                      uint32_t closest, bool& from_votes);
  // What the system answered when the title asked who the player with the
  // tracking ID is (0x2C00D): their slot, kAnswerNobody or kAnswerUndecided.
  void OnMatchAnswered(uint32_t tracking_id, uint32_t answer);
  // The title found who it enrolled in the slot to be the profile's owner
  // (0x2C001): signs them in if they aren't and binds the slot to them.
  X_HRESULT OnProfileRecognized(uint32_t slot, uint64_t xuid);
  // Waits for the enrollment asked for to be answered, if there is one.
  void WaitForEnrollment(std::chrono::milliseconds timeout);
  // The title saved the faces it has learned (0x2A004, "NuiIdentity").
  void OnFacesSaved();
  // How often it has.
  uint32_t faces_saved();
  // As RequestEnrollment, but once the title has saved the face it is learning,
  // and waits for the answer. A title starts learning a new face as it asks for
  // the sign-in, and refuses an enrollment until it is through (0x83010008,
  // 58410B79 at 0x821BAF18). That takes it a few frames, now and then seconds.
  // faces_saved_before: faces_saved when the title asked. For a thread that may
  // wait. False if the title is going: nothing of its kernel is to be used
  // then.
  bool EnrollOnceLearned(uint32_t tracking_id, uint32_t user_index,
                         uint32_t faces_saved_before);
  // What the title answered an enrollment with (0x2C003).
  void OnEnrollmentResult(uint32_t result, uint32_t tracking_id, uint32_t slot);

  bool GetUserIndex(uint32_t slot, uint32_t& user_index_out);
  // The user index of the profile the player with the tracking ID was last
  // recognized as.
  bool GetPlayerUserIndex(uint32_t tracking_id, uint32_t& user_index_out);
  bool GetSlot(uint32_t user_index, uint32_t& slot_out);
  // Lets go of the slot bound to the profile signed in as user_index, as
  // the console's Kinect ID setup does before enrolling them again. Returns
  // whether there was one.
  bool UnbindUser(uint32_t user_index);
  // Someone signed in or out: lets go of the slots of profiles that are no
  // longer signed in where they were, as xam 17559 does (0x816DFFA0).
  void OnSignInChanged();

 private:
  // Calls the title's handler with the message and a buffer of the words, on
  // a thread of its own: it's guest code, and the title may be holding its
  // identity runtime's lock where it tells the system something.
  void CallHandler(uint32_t handler, uint32_t message,
                   std::vector<uint32_t> words);
  // Runs the work, which calls into the title, on a thread of its own.
  void RunOnOwnThread(std::function<void()> work);

  static constexpr uint32_t kNoUser = 0xFF;

  KernelState* kernel_state_;
  std::mutex mutex_;
  std::condition_variable enrollment_answered_;
  std::condition_variable faces_saved_changed_;
  uint32_t faces_saved_ = 0;
  uint32_t handler_ = 0;
  void BindSlot(uint32_t slot, uint32_t user_index);
  bool FindUserIndex(uint32_t slot, uint32_t& user_index_out);
  bool FindSlot(uint32_t user_index, uint32_t& slot_out);
  // Has the title read the bindings again (0x2C00F, with the user they
  // changed for), then tells everyone they changed (0x6001D), for one user
  // after the other. Without the lock held. On the calling thread, for a
  // change a title's own call makes, at once there; else on a thread of its
  // own.
  void AnnounceBindings(std::vector<uint32_t> user_indices,
                        bool on_calling_thread = false);

  // The last answer for each tracking ID.
  struct MatchAnswer {
    uint32_t tracking_id;
    uint32_t answer;
  };
  MatchAnswer match_answers_[8] = {};
  uint32_t next_match_answer_ = 0;
  // xam's votes, for up to 6 tracked players, each counting votes for the
  // eight slots while active. last_used picks the entry to reuse.
  struct MatchTally {
    uint32_t tracking_id;
    bool active;
    uint16_t votes[kSlotCount];
    uint64_t last_used;
  };
  MatchTally match_tallies_[6] = {};
  uint64_t match_tally_clock_ = 0;
  // The enrollment asked for and not answered yet.
  uint32_t pending_tracking_id_ = 0;
  uint32_t pending_user_index_ = kNoUser;
  object_ref<XHostThread> request_thread_;
  // Our threads that may be in the title's code, and whether it is going.
  std::atomic<uint32_t> threads_running_{0};
  bool stopping_ = false;
};

}  // namespace nui
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_NUI_NUI_IDENTITY_H_
