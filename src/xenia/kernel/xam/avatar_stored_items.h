/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_AVATAR_STORED_ITEMS_H_
#define XENIA_KERNEL_XAM_AVATAR_STORED_ITEMS_H_

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "xenia/kernel/xam/content_manager.h"
#include "xenia/xbox.h"

namespace xe {
namespace kernel {
namespace xam {

// Avatar items kept as content, given by titles or bought: a package of type
// 0x9000 for each, shared by all profiles (XUID 0), under the item's title and
// named after its asset ID in 32 hex digits (0x816756D0 in xam 17559). It holds
// the item (asset_v2.bin, an STRB container) and its picture (icon.png).

// The package's content record.
XCONTENT_AGGREGATE_DATA GetStoredAvatarItemContent(const uint8_t* asset_id);

struct StoredAvatarItem {
  std::array<uint8_t, 16> asset_id = {};
  uint32_t subcategory = 0;
  bool colorizable = false;
  // As the package has it; 0 for the first avatar skeleton.
  uint8_t skeleton_mask = 0;
  std::u16string name;
};
// Reads what the package says of its item. False if it isn't stored.
bool GetStoredAvatarItem(const uint8_t* asset_id, StoredAvatarItem* item);
// Every item stored.
std::vector<StoredAvatarItem> ListStoredAvatarItems();
// A file of the item's package.
bool ReadStoredAvatarItemFile(const uint8_t* asset_id, std::string_view name,
                              std::vector<uint8_t>* out);
constexpr std::string_view kStoredAvatarItemAsset = "asset_v2.bin";
constexpr std::string_view kStoredAvatarItemIcon = "icon.png";

// Copies an award of the running title from the title's AvatarAwards package to
// the stored items, unless it is there. X_ERROR_FILE_NOT_FOUND if the title
// does not come with it.
X_RESULT InstallAvatarAward(const uint8_t* asset_id);

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_AVATAR_STORED_ITEMS_H_
