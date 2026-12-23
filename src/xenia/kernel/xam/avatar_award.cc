/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/avatar_award.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

#include "xenia/base/memory.h"
#include "xenia/kernel/xam/avatar_assets.h"

namespace xe {
namespace kernel {
namespace xam {
namespace avatar_award {

namespace {
// A GPD entry's fields (X_XDBF_GPD_AVATAR_AWARD).
constexpr size_t kEntryAssetId = 4;
constexpr size_t kEntryImageId = 20;
constexpr size_t kEntryFlags = 24;
constexpr size_t kEntryTime = 28;
constexpr size_t kEntrySubcategory = 36;
constexpr size_t kEntrySize = 44;

// The big-endian string at offset, which moves past its terminator.
std::span<const uint8_t> NextString(std::span<const uint8_t> entry,
                                    size_t* offset) {
  const size_t start = std::min(*offset, entry.size());
  size_t end = start;
  while (end + 2 <= entry.size() && (entry[end] || entry[end + 1])) {
    end += 2;
  }
  *offset = end + 2;
  return entry.subspan(start, end - start);
}

// Copies as much of a big-endian string as fits, always with a terminator.
void CopyString(std::span<const uint8_t> string, uint8_t* out,
                size_t max_chars) {
  const size_t size = std::min(string.size(), (max_chars - 1) * 2);
  std::memcpy(out, string.data(), size);
  std::memset(out + size, 0, max_chars * 2 - size);
}
void CopyString(std::u16string_view string, uint8_t* out, size_t max_chars) {
  std::memset(out, 0, max_chars * 2);
  for (size_t i = 0; i < std::min(string.size(), max_chars - 1); ++i) {
    xe::store_and_swap<uint16_t>(out + 2 * i, uint16_t(string[i]));
  }
}
}  // namespace

RecordsResult WriteRecords(std::span<uint8_t> buffer, uint32_t guest_buffer,
                           uint32_t count, uint32_t flags, uint32_t start,
                           std::span<const std::vector<uint8_t>> entries) {
  constexpr uint32_t kNoMoreItems = 18;
  constexpr uint32_t kBufferTooSmall = 122;
  // The records come first, the strings after room for all of them
  // (0x81908328).
  const uint64_t records_size = uint64_t(count) * kRecordSize;
  if (buffer.size() < records_size) {
    return {kBufferTooSmall};
  }
  size_t strings = size_t(records_size);
  RecordsResult result;
  uint32_t failed = 0;
  for (size_t i = start; i < entries.size() && result.written < count; ++i) {
    if ((flags & kStringFlags) &&
        buffer.size() - strings < kRecordStringsSize) {
      return {kBufferTooSmall};
    }
    const std::span<const uint8_t> entry = entries[i];
    if (entry.size() < kEntrySize) {
      ++failed;
      continue;
    }
    if (entry.size() > kMaxEntrySize) {
      return {kBufferTooSmall};
    }
    uint8_t* record = &buffer[size_t(result.written) * kRecordSize];
    std::memset(record, 0, kRecordSize);
    xe::store_and_swap<uint32_t>(record, AwardIndex(&entry[kEntryAssetId]));
    std::memcpy(record + 4, &entry[kEntryAssetId], 16);
    std::memcpy(record + 32, &entry[kEntryImageId], 4);
    const uint32_t entry_flags = LoadId32(&entry[kEntryFlags]);
    // Only awards earned online have a time (0x8192D774).
    if (entry_flags & kFlagEarnedOnline) {
      std::memcpy(record + 36, &entry[kEntryTime], 8);
    }
    std::memcpy(record + 44, &entry[kEntryFlags], 4);
    std::memcpy(record + 48, &entry[kEntrySubcategory], 4);
    size_t offset = LoadId32(&entry[0]);
    for (const auto& [flag, field] : {std::pair<uint32_t, uint32_t>{1, 20},
                                      std::pair<uint32_t, uint32_t>{2, 24},
                                      std::pair<uint32_t, uint32_t>{4, 28}}) {
      const bool present = offset < entry.size();
      const std::span<const uint8_t> string = NextString(entry, &offset);
      if (!(flags & flag) || !present || buffer.size() - strings < 2) {
        continue;
      }
      const size_t chars =
          std::min(string.size() / 2 + 1, (buffer.size() - strings) / 2);
      CopyString(string, &buffer[strings], chars);
      xe::store_and_swap<uint32_t>(record + field,
                                   guest_buffer + uint32_t(strings));
      strings += chars * 2;
    }
    ++result.written;
  }
  if (!result.written) {
    return {kNoMoreItems};
  }
  result.consumed = result.written + failed;
  return result;
}

namespace {
void WriteEnumRecordId(const uint8_t* asset_id, uint32_t record_flags,
                       const InstalledItem& item, uint8_t* out) {
  std::memset(out, 0, kAvatarEnumRecordSize);
  std::memcpy(out, asset_id, 16);
  std::memcpy(out + 0x10, asset_id, 4);
  out[0x14] = BodyType(asset_id);
  if (item.installed) {
    record_flags |= 0x400;
    // An item without a mask is for the first skeleton (0x819821A8).
    out[0x2C0] = item.skeleton_mask ? item.skeleton_mask : 1;
  }
  xe::store_and_swap<uint32_t>(out + 0x18, record_flags);
}
}  // namespace

bool WriteAwardEnumRecord(std::span<const uint8_t> entry, uint32_t slots,
                          uint8_t gender, uint32_t flags, uint32_t title_id,
                          std::u16string_view title_name,
                          const InstalledItem& item, uint8_t* out) {
  if (entry.size() < kEntrySize) {
    return false;
  }
  const uint8_t* asset_id = &entry[kEntryAssetId];
  const uint32_t award_flags = LoadId32(&entry[kEntryFlags]);
  const bool earned = award_flags & kFlagEarned;
  if (!(Slots(asset_id) & slots) || !(BodyType(asset_id) & gender) ||
      ((flags & kListEarnedOnly) && !earned)) {
    return false;
  }
  const bool secret = !earned && !(award_flags & kFlagShowUnearned);
  WriteEnumRecordId(asset_id,
                    0x101 | (award_flags & kFlagColorizable ? 0x8 : 0) |
                        (earned ? 0x200 : 0) | (secret ? 0x800 : 0),
                    item, out);
  std::memcpy(out + 0xC0, &entry[kEntrySubcategory], 4);
  xe::store_and_swap<uint32_t>(out + 0x234, title_id);
  std::memcpy(out + 0x2B8, &entry[kEntryTime], 8);
  if (!(flags & kListNames)) {
    return true;
  }
  size_t offset = LoadId32(&entry[0]);
  const auto name = NextString(entry, &offset);
  const auto earned_text = NextString(entry, &offset);
  const auto unearned_text = NextString(entry, &offset);
  CopyString(name, out + 0xE4, 64);
  if (earned) {
    CopyString(earned_text, out + 0x16C, 100);
  } else if (!secret) {
    CopyString(unearned_text, out + 0x16C, 100);
  }
  CopyString(title_name, out + 0x238, 64);
  return true;
}

bool WriteStoredItemEnumRecord(const uint8_t* asset_id, uint32_t slots,
                               uint8_t gender, uint32_t flags,
                               const InstalledItem& item, uint8_t* out) {
  if (!item.installed || Source(asset_id) != kSourceMarketplace ||
      !(Slots(asset_id) & slots) || !(BodyType(asset_id) & gender)) {
    return false;
  }
  WriteEnumRecordId(asset_id, item.colorizable ? 0x9 : 0x1, item, out);
  xe::store_and_swap<uint32_t>(out + 0xC0, item.subcategory);
  if (flags & kListNames) {
    CopyString(item.name, out + 0xE4, 64);
  }
  return true;
}

}  // namespace avatar_award
}  // namespace xam
}  // namespace kernel
}  // namespace xe
