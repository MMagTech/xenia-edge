/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_AVATAR_AWARD_H_
#define XENIA_KERNEL_XAM_AVATAR_AWARD_H_

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace xe {
namespace kernel {
namespace xam {

// The items titles give players' avatars, as the console's xam (17559) keeps
// and lists them. A title's SPA describes them (AvatarAwardTableEntry), the
// title's GPD in a player's profile holds who earned them
// (X_XDBF_GPD_AVATAR_AWARD), and the items themselves are packages of content
// type 0x9000 every profile shares (avatar_stored_items.h).
//
// The rules for the records and the enumerator were read by davicarlos and are
// ported from Kixenia (https://github.com/davicarlos/kixenia,
// src/xenia/kernel/util/avatar_award.h and avatar_asset_enum.h).
namespace avatar_award {

// An asset ID's fields: the slots it fills (bytes 0 to 3), for awards the index
// the title gives it by (4 and 5), where it comes from (the low half of byte
// 6), whose body it fits (of byte 7: 1 male, 2 female, 3 both) and its title
// (12 to 15).
constexpr uint8_t kSourcePack = 0;
constexpr uint8_t kSourceAward = 1;
constexpr uint8_t kSourceMarketplace = 2;
constexpr uint8_t kSourceTitle = 0xF;

inline uint32_t LoadId32(const uint8_t* p) {
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 |
         p[3];
}
inline uint32_t Slots(const uint8_t* asset_id) { return LoadId32(asset_id); }
inline uint16_t AwardIndex(const uint8_t* asset_id) {
  return uint16_t(asset_id[4] << 8 | asset_id[5]);
}
inline uint8_t Source(const uint8_t* asset_id) { return asset_id[6] & 0xF; }
inline uint8_t BodyType(const uint8_t* asset_id) { return asset_id[7] & 0xF; }
inline uint32_t TitleId(const uint8_t* asset_id) {
  return LoadId32(asset_id + 12);
}

// The key of an award's entry in the GPD (0x81927A80).
inline uint64_t GpdKey(const uint8_t* asset_id) {
  return uint64_t(TitleId(asset_id)) << 32 |
         uint64_t(AwardIndex(asset_id)) << 16 |
         uint64_t(BodyType(asset_id)) << 8;
}

constexpr uint32_t kFlagShowUnearned = 0x8;
constexpr uint32_t kFlagEarnedOnline = 0x10000;
constexpr uint32_t kFlagEarned = 0x20000;
constexpr uint32_t kFlagNotEarnable = 0x40000;
constexpr uint32_t kFlagAwarded = 0x100000;
constexpr uint32_t kFlagColorizable = 0x1000000;

// 0x8192A454: an entry with either flag is left as it is.
inline bool CanAward(uint32_t flags) {
  return !(flags & (kFlagEarned | kFlagNotEarnable));
}
// 0x8192A4A8.
inline uint32_t AwardedFlags(uint32_t definition_flags, bool online) {
  return definition_flags | kFlagEarned | kFlagAwarded |
         (online ? kFlagEarnedOnline : 0);
}

// A title's counters in the profile (0x81921130): every entry counts, so an
// award with one for each body counts twice.
struct BodyCounts {
  uint8_t all = 0;
  uint8_t male = 0;
  uint8_t female = 0;
  void Add(uint8_t body_type) {
    ++all;
    male += body_type & 1;
    female += (body_type >> 1) & 1;
  }
};

// XamUserCreateAvatarAssetEnumerator's items (0x8192D3B0): 52-byte records,
// each with room for 464 bytes of strings if flags ask for any (1 the name, 2
// the earned description, 4 the unearned one).
constexpr uint32_t kRecordSize = 52;
constexpr uint32_t kRecordStringsSize = 464;
constexpr uint32_t kStringFlags = 7;
// The console copies each entry to a buffer of this size and fails one that
// does not fit (0x81924640).
constexpr size_t kMaxEntrySize = 508;

inline uint32_t RecordsSize(uint32_t count, uint32_t flags) {
  return count *
         (kRecordSize + (flags & kStringFlags ? kRecordStringsSize : 0));
}

struct RecordsResult {
  // A Win32 error: 0, 18 (no more items) or 122 (the buffer is too small).
  uint32_t error = 0;
  uint32_t written = 0;
  // How far the enumerator moves.
  uint32_t consumed = 0;
};
// Writes one XamEnumerate's records to buffer, which the guest sees at
// guest_buffer: the entries (GPD entries with their strings, in the order they
// are listed, empty for one that could not be read) from index start on, up to
// count.
RecordsResult WriteRecords(std::span<uint8_t> buffer, uint32_t guest_buffer,
                           uint32_t count, uint32_t flags, uint32_t start,
                           std::span<const std::vector<uint8_t>> entries);

// What is known of an item's package, if it is there.
struct InstalledItem {
  bool installed = false;
  uint32_t subcategory = 0;
  bool colorizable = false;
  // The avatar skeletons it fits: 1 the first, 2 the one since Kinect.
  uint8_t skeleton_mask = 0;
  std::u16string_view name;
};

// XamAvatarBeginEnumAssets' flags for stored items.
constexpr uint32_t kListNames = 0x1;
constexpr uint32_t kListEarnedOnly = 0x20;

// XamAvatarEnumAssets' record (kAvatarEnumRecordSize bytes) for an award, as
// the console's xam fills it (0x81980C28), from its GPD entry. False if the
// award does not pass the filter.
bool WriteAwardEnumRecord(std::span<const uint8_t> entry, uint32_t slots,
                          uint8_t gender, uint32_t flags, uint32_t title_id,
                          std::u16string_view title_name,
                          const InstalledItem& item, uint8_t* out);
// And for an item bought for the avatar, which only its package tells of
// (0x81980548).
bool WriteStoredItemEnumRecord(const uint8_t* asset_id, uint32_t slots,
                               uint8_t gender, uint32_t flags,
                               const InstalledItem& item, uint8_t* out);

}  // namespace avatar_award

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_AVATAR_AWARD_H_
