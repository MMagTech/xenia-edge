/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/avatar_stored_items.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <span>

#include "third_party/fmt/include/fmt/format.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/base/memory.h"
#include "xenia/base/string_util.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/util/shim_utils.h"
#include "xenia/kernel/xam/avatar_award.h"
#include "xenia/kernel/xam/xam_content_device.h"
#include "xenia/vfs/device.h"
#include "xenia/vfs/devices/xcontent_container_device.h"
#include "xenia/vfs/entry.h"
#include "xenia/vfs/file.h"
#include "xenia/vfs/virtual_file_system.h"

namespace xe {
namespace kernel {
namespace xam {

namespace {
// Items are around 100 KB; anything far larger isn't one.
constexpr size_t kMaxItemFileSize = 16 << 20;

bool ReadEntry(vfs::Entry* entry, std::vector<uint8_t>* out) {
  vfs::File* file = nullptr;
  if (!entry || (entry->attributes() & vfs::kFileAttributeDirectory) ||
      entry->size() > kMaxItemFileSize ||
      entry->Open(vfs::FileAccess::kFileReadData, &file) != X_STATUS_SUCCESS) {
    return false;
  }
  out->resize(entry->size());
  size_t read = 0;
  const X_STATUS status = file->ReadSync(std::span<uint8_t>(*out), 0, &read);
  file->Destroy();
  return XSUCCEEDED(status) && read == out->size();
}

// A file at the top of a package.
bool ReadPackageFile(vfs::Device* package, std::string_view name,
                     std::vector<uint8_t>* out) {
  return package && package->Initialize() &&
         ReadEntry(package->ResolvePath(name), out);
}

std::string AssetIdName(const uint8_t* asset_id) {
  std::string name;
  for (size_t i = 0; i < 16; ++i) {
    name += fmt::format("{:02X}", asset_id[i]);
  }
  return name;
}

bool ParseAssetIdName(std::string_view name, uint8_t* asset_id) {
  if (name.size() != 32 || !std::ranges::all_of(name, [](char c) {
        return std::isxdigit(static_cast<unsigned char>(c));
      })) {
    return false;
  }
  for (size_t i = 0; i < 16; ++i) {
    asset_id[i] = xe::string_util::from_string<uint8_t>(
        std::string(name.substr(2 * i, 2)), true);
  }
  return true;
}

// The avatar item's part of the metadata is little-endian in packages, unlike
// the rest.
uint32_t LoadLE32(const void* p) {
  uint8_t bytes[4];
  std::memcpy(bytes, p, 4);
  return uint32_t(bytes[0]) | uint32_t(bytes[1]) << 8 |
         uint32_t(bytes[2]) << 16 | uint32_t(bytes[3]) << 24;
}
}  // namespace

XCONTENT_AGGREGATE_DATA GetStoredAvatarItemContent(const uint8_t* asset_id) {
  XCONTENT_AGGREGATE_DATA data;
  std::memset(&data, 0, sizeof(data));
  data.device_id = static_cast<uint32_t>(DummyDeviceId::HDD);
  data.content_type = XContentType::kAvatarItem;
  data.set_file_name(AssetIdName(asset_id));
  data.xuid = 0;
  data.title_id = avatar_award::TitleId(asset_id);
  return data;
}

bool GetStoredAvatarItem(const uint8_t* asset_id, StoredAvatarItem* item) {
  std::vector<uint8_t> buffer;
  auto* content_manager = kernel_state()->content_manager();
  if (content_manager->GetContentMetadata(0,
                                          GetStoredAvatarItemContent(asset_id),
                                          &buffer) != X_ERROR_SUCCESS ||
      buffer.size() < sizeof(vfs::XContentMetadata)) {
    return false;
  }
  auto metadata = std::make_unique<vfs::XContentMetadata>();
  std::memcpy(static_cast<void*>(metadata.get()), buffer.data(),
              sizeof(vfs::XContentMetadata));
  const auto& asset = metadata->metadata_v2.avatar_asset_data;
  std::copy_n(asset_id, 16, item->asset_id.begin());
  item->subcategory = LoadLE32(&asset.sub_category);
  item->colorizable = LoadLE32(&asset.colorizable) != 0;
  item->skeleton_mask = asset.skeleton_version_mask;
  item->name = metadata->display_name(XLanguage::kEnglish);
  return true;
}

std::vector<StoredAvatarItem> ListStoredAvatarItems() {
  constexpr uint32_t kDevice = static_cast<uint32_t>(DummyDeviceId::HDD);
  auto* content_manager = kernel_state()->content_manager();
  std::vector<StoredAvatarItem> items;
  for (const uint32_t title_id :
       content_manager->ListContentTitleIds(kDevice, 0)) {
    for (const auto& data : content_manager->ListContent(
             kDevice, 0, title_id, XContentType::kAvatarItem)) {
      std::array<uint8_t, 16> asset_id;
      StoredAvatarItem item;
      if (ParseAssetIdName(data.file_name(), asset_id.data()) &&
          GetStoredAvatarItem(asset_id.data(), &item)) {
        items.push_back(std::move(item));
      }
    }
  }
  return items;
}

bool ReadStoredAvatarItemFile(const uint8_t* asset_id, std::string_view name,
                              std::vector<uint8_t>* out) {
  std::filesystem::path path;
  if (kernel_state()->content_manager()->ResolvePackageHostPath(
          0, GetStoredAvatarItemContent(asset_id), path) != X_ERROR_SUCCESS) {
    return false;
  }
  std::error_code ec;
  if (std::filesystem::is_directory(path, ec)) {
    // An extracted package.
    const auto file = xe::filesystem::FindChildIgnoringCase(path, name);
    if (file.empty() ||
        std::filesystem::file_size(file, ec) > kMaxItemFileSize) {
      return false;
    }
    *out = xe::filesystem::ReadAllBytes(file);
    return !out->empty();
  }
  if (!std::filesystem::is_regular_file(path, ec)) {
    return false;
  }
  auto device = vfs::XContentContainerDevice::CreateContentDevice("", path);
  return ReadPackageFile(device.get(), name, out);
}

X_RESULT InstallAvatarAward(const uint8_t* asset_id) {
  std::filesystem::path path;
  if (const X_RESULT result =
          kernel_state()->content_manager()->ResolvePackageHostPath(
              0, GetStoredAvatarItemContent(asset_id), path)) {
    return result;
  }
  std::error_code ec;
  if (std::filesystem::exists(path, ec)) {
    return X_ERROR_SUCCESS;
  }
  // 0x81909D30: the packages of the title's awards are in one more package,
  // each named after its asset ID as a GUID. A title update's comes before the
  // title's own.
  const uint8_t* id = asset_id;
  const std::string name = fmt::format(
      "{:08x}-{:04x}-{:02x}{:02x}-{:02x}{:02x}-{:02x}{:02x}{:02x}{:02x}{:02x}"
      "{:02x}.acp",
      avatar_award::Slots(id), avatar_award::AwardIndex(id), id[6], id[7],
      id[8], id[9], id[10], id[11], id[12], id[13], id[14], id[15]);
  for (const char* awards_path :
       {"update:\\AvatarAwards", "game:\\AvatarAwards"}) {
    vfs::Entry* awards =
        kernel_state()->file_system()->ResolvePath(awards_path);
    if (!awards || (awards->attributes() & vfs::kFileAttributeDirectory)) {
      continue;
    }
    auto device = vfs::XContentContainerDevice::CreateContentDevice("", awards);
    std::vector<uint8_t> package;
    if (!ReadPackageFile(device.get(), name, &package)) {
      continue;
    }
    // Written under another name first, so an interrupted copy is never taken
    // for the item.
    std::filesystem::create_directories(path.parent_path(), ec);
    std::filesystem::path partial = path;
    partial += ".partial";
    FILE* file = xe::filesystem::OpenFile(partial, "wb");
    bool written = false;
    if (file) {
      written = std::fwrite(package.data(), 1, package.size(), file) ==
                package.size();
      written = !std::fclose(file) && written;
    }
    if (written) {
      std::filesystem::rename(partial, path, ec);
      written = !ec;
    }
    if (!written) {
      XELOGE("Avatars: the award {} couldn't be stored", name);
      std::filesystem::remove(partial, ec);
      return X_ERROR_ACCESS_DENIED;
    }
    XELOGI("Avatars: stored the award {} ({} bytes)", name, package.size());
    return X_ERROR_SUCCESS;
  }
  XELOGW("Avatars: the title doesn't come with its award {}", name);
  return X_ERROR_FILE_NOT_FOUND;
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe
