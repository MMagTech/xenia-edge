/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// Ported from Kixenia, by davicarlos (https://github.com/davicarlos/kixenia,
// src/xenia/kernel/xam/xam_avatar_award_enum.cc).

#include <vector>

#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/util/shim_utils.h"
#include "xenia/kernel/xam/avatar_award.h"
#include "xenia/kernel/xam/xam_private.h"
#include "xenia/kernel/xam/xam_state.h"
#include "xenia/kernel/xenumerator.h"
#include "xenia/memory.h"
#include "xenia/xbox.h"

namespace xe {
namespace kernel {
namespace xam {

// Lists a title's avatar awards from the user's GPD, read at each XamEnumerate
// (0x819082C8).
class XAvatarAssetEnumerator : public XEnumerator {
 public:
  XAvatarAssetEnumerator(KernelState* kernel_state, uint32_t item_count,
                         uint32_t user_index, uint32_t title_id, uint32_t flags,
                         uint32_t start, bool has_xuid)
      : XEnumerator(kernel_state, item_count,
                    avatar_award::RecordsSize(1, flags)),
        item_count_(item_count),
        user_index_(user_index),
        title_id_(title_id),
        flags_(flags),
        next_(start),
        has_xuid_(has_xuid) {}

  uint32_t WriteItems(uint8_t* buffer_data, uint32_t buffer_size,
                      uint32_t* written_count) override {
    *written_count = 0;
    const auto profile =
        kernel_state()->xam_state()->GetUserProfile(user_index_);
    if (!profile) {
      return X_ERROR_INVALID_PARAMETER;
    }
    // Another player's awards come from Xbox Live, whose every failure is no
    // more items.
    if (has_xuid_) {
      return X_ERROR_NO_MORE_FILES;
    }
    const auto entries =
        kernel_state()->xam_state()->user_tracker()->GetUserTitleAvatarAwards(
            profile->xuid(), title_id_);
    const auto result = avatar_award::WriteRecords(
        {buffer_data, buffer_size},
        kernel_state()->memory()->HostToGuestVirtual(buffer_data), item_count_,
        flags_, next_, entries);
    next_ += result.consumed;
    *written_count = result.written;
    return result.error;
  }

 private:
  const uint32_t item_count_;
  const uint32_t user_index_;
  const uint32_t title_id_;
  const uint32_t flags_;
  uint32_t next_;
  const bool has_xuid_;
};

// 0x81670040.
dword_result_t XamUserCreateAvatarAssetEnumerator_entry(
    dword_t user_index, dword_t title_id, qword_t xuid, dword_t flags,
    dword_t start_index, dword_t item_count, lpdword_t buffer_size_ptr,
    lpdword_t handle_ptr) {
  if (user_index >= XUserMaxUserCount || !item_count || !buffer_size_ptr ||
      !handle_ptr) {
    return X_ERROR_INVALID_PARAMETER;
  }
  *buffer_size_ptr = avatar_award::RecordsSize(item_count, flags);
  *handle_ptr = X_INVALID_HANDLE_VALUE;
  if (!xuid && !kernel_state()->xam_state()->GetUserProfile(
                   static_cast<uint32_t>(user_index))) {
    return X_ERROR_FUNCTION_FAILED;
  }
  auto e = object_ref<XAvatarAssetEnumerator>(new XAvatarAssetEnumerator(
      kernel_state(), item_count, user_index,
      title_id ? uint32_t(title_id) : kernel_state()->title_id(), flags,
      start_index, xuid != 0));
  const auto result = e->Initialize(user_index, 0xFB, 0xB0070, 0xB000B, 0);
  if (XFAILED(result)) {
    return result;
  }
  *handle_ptr = e->handle();
  return X_ERROR_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamUserCreateAvatarAssetEnumerator, kAvatars, kImplemented);

}  // namespace xam
}  // namespace kernel
}  // namespace xe

DECLARE_XAM_EMPTY_REGISTER_EXPORTS(AvatarAward);
