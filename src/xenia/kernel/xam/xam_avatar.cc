/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// Avatar parts started by dcwestra (https://github.com/dcwestra/xenia-edge).

#include "xenia/kernel/xam/xam_avatar.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <mutex>
#include <random>
#include <vector>

#include "xenia/base/logging.h"
#include "xenia/emulator.h"
#include "xenia/kernel/util/shim_utils.h"
#include "xenia/kernel/xam/avatar_assets.h"
#include "xenia/kernel/xam/avatar_award.h"
#include "xenia/kernel/xam/avatar_stored_items.h"
#include "xenia/kernel/xam/xam_private.h"
#include "xenia/kernel/xam/xam_state.h"
#include "xenia/memory.h"

DEFINE_bool(allow_avatar_initialization, false,
            "Enable Avatar Initialization\n"
            "Only set true when testing Avatar games. Certain games may crash "
            "due to requirement of full avatar implementation.",
            "Kernel");

namespace xe {
namespace kernel {
namespace xam {

namespace {
// Writes GPU data as file reads do, so the GPU drops what it had of the pages.
void WriteGpuData(uint32_t address, const uint8_t* data, size_t size) {
  Memory* memory = kernel_state()->memory();
  BaseHeap* heap = memory->LookupHeap(address);
  if (heap && heap->heap_type() == HeapType::kGuestPhysical &&
      memory->LookupHeap(address + uint32_t(size) - 1) == heap) {
    auto physical_heap = static_cast<PhysicalHeap*>(heap);
    physical_heap->TriggerCallbacks(global_critical_region::AcquireDirect(),
                                    address, uint32_t(size), true, true);
    std::memcpy(
        memory->TranslatePhysical(physical_heap->GetPhysicalAddress(address)),
        data, size);
    return;
  }
  std::memcpy(memory->TranslateVirtual(address), data, size);
}

// XamAvatarGetAssets' result, as titles read it: +0 the skeleton {+0 bone
// count, +4 bones of 96 bytes}, +8 the model count, +12 their asset IDs (32
// bytes each), +16 their entries (52 bytes each: the model header's first 7
// words, the batch count at +20; +28 and +48 the textures, 44 bytes each;
// +32 the GPU data, +36 the vertex buffer, +40 the index buffer, +44 the
// draw batches, 512 bytes each). The data is in the GPU resource buffer.
// The other handedness (flip) turns the skeleton as the console's xam does
// (0x81970830 in xam 17559): each bone's z and the x and y of its rotations
// negated. Kixenia (github.com/davicarlos/kixenia) reads it the same way.
// The body's height and weight set each bone's scale and the root's local
// position (0x819660A0, 0x81975C00).
// What the avatar holds isn't in the lists: +4 points to {+0 its skeleton,
// +4 its asset ID, +20 its slots, +24 its colors, +36 its entry, +88 its
// animation object or 0} (0x81966C98).
void WriteAvatarAssetsResult(uint32_t result, uint32_t result_size,
                             uint32_t gpu, uint32_t gpu_size,
                             const AvatarAssets& assets, bool flip,
                             bool flip_animation, const AvatarBodyScale& body) {
  constexpr uint32_t kSkeletonOffset = 0x40;
  constexpr uint32_t kBonesOffset = 0x100;
  Memory* memory = kernel_state()->memory();
  std::memset(memory->TranslateVirtual(result), 0, result_size);
  auto words = [memory](uint32_t address) {
    return memory->TranslateVirtual<xe::be<uint32_t>*>(address);
  };
  auto float_bits = [](float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
  };
  words(result)[0] = result + kSkeletonOffset;
  // A skeleton is {bone count, bones}. Bones: {parent, first child, next
  // sibling, 0}, then float4 model position, model rotation, local position,
  // local rotation and scale. The factors are the root's local position's.
  auto write_skeleton = [&](uint32_t skeleton, uint32_t bones_address,
                            std::span<const AvatarBone> bones,
                            const float* root_factors, auto&& bone_scale) {
    words(skeleton)[0] = uint32_t(bones.size());
    words(skeleton)[1] = bones_address;
    for (size_t i = 0; i < bones.size(); ++i) {
      const AvatarBone& bone = bones[i];
      xe::be<uint32_t>* b = words(bones_address + uint32_t(96 * i));
      b[0] = bone.parent;
      b[1] = bone.first_child;
      b[2] = bone.next_sibling;
      for (size_t k = 0; k < 3; ++k) {
        const float sign = flip && k == 2 ? -1.0f : 1.0f;
        b[4 + k] = float_bits(sign * bone.model_position[k]);
        const float root = i == 0 ? root_factors[k] : 1.0f;
        b[12 + k] = float_bits(sign * bone.local_position[k] * root);
      }
      for (size_t k = 0; k < 4; ++k) {
        const float sign = flip && k < 2 ? -1.0f : 1.0f;
        b[8 + k] = float_bits(sign * bone.model_rotation[k]);
        b[16 + k] = float_bits(sign * bone.local_rotation[k]);
        b[20 + k] = float_bits(bone_scale(i, k));
      }
      b[7] = b[15] = float_bits(1.0f);
    }
  };
  write_skeleton(result + kSkeletonOffset, result + kBonesOffset,
                 kAvatarSkeleton, body.root_position.data(),
                 [&](size_t i, size_t k) { return body.bones[i][k]; });
  uint32_t cursor =
      result + kBonesOffset + uint32_t(96 * kAvatarSkeleton.size());
  if (!gpu || assets.gpu_data.empty() || assets.gpu_data.size() > gpu_size) {
    if (!assets.gpu_data.empty()) {
      XELOGE("Avatars: the avatar's {} bytes of GPU data don't fit in {}",
             assets.gpu_data.size(), gpu_size);
    }
    return;
  }
  const AvatarAssetModel* prop = nullptr;
  uint32_t count = 0;
  uint32_t needed = cursor - result;
  for (const AvatarAssetModel& model : assets.models) {
    if (model.slots & kAvatarSlotProp) {
      prop = &model;
      needed += kAvatarPropSize + 0x20;
    } else {
      ++count;
      needed += 32 + 52;
    }
    needed += 44 * uint32_t(model.textures.size()) +
              512 * uint32_t(model.batches.size());
  }
  if (needed > result_size) {
    XELOGE("Avatars: the avatar's {} bytes of models don't fit in {}", needed,
           result_size);
    return;
  }
  WriteGpuData(gpu, assets.gpu_data.data(), assets.gpu_data.size());
  const uint32_t ids = cursor;
  const uint32_t entries = ids + 32 * count;
  cursor = entries + 52 * count;
  words(result)[2] = count;
  words(result)[3] = ids;
  words(result)[4] = entries;
  // As the manifest holds them (0x819669A0).
  auto write_id = [&](uint32_t address, const AvatarAssetModel& model) {
    std::memcpy(memory->TranslateVirtual(address), model.asset_id.data(),
                model.asset_id.size());
    words(address)[4] = model.slots << 16;
    for (size_t k = 0; k < model.custom_colors.size(); ++k) {
      words(address)[5 + k] = model.custom_colors[k];
    }
  };
  auto write_entry = [&](uint32_t address, const AvatarAssetModel& model) {
    xe::be<uint32_t>* e = words(address);
    for (size_t k = 0; k < model.header.size(); ++k) {
      e[k] = model.header[k];
    }
    const uint32_t textures = cursor;
    for (const auto& texture : model.textures) {
      xe::be<uint32_t>* t = words(cursor);
      for (size_t k = 0; k < texture.size(); ++k) {
        t[k] = texture[k];
      }
      t[9] = gpu + texture[9];
      cursor += 44;
    }
    const uint32_t batches = cursor;
    for (const auto& batch : model.batches) {
      std::memcpy(memory->TranslateVirtual(cursor), batch.data(), batch.size());
      xe::be<uint32_t>* b = words(cursor);
      b[126] = gpu + b[126];
      b[127] = gpu + b[127];
      cursor += 512;
    }
    e[5] = uint32_t(model.batches.size());
    e[7] = textures;
    e[8] = gpu + model.gpu_offset;
    e[9] = gpu + model.vb_offset;
    e[10] = gpu + model.ib_offset;
    e[11] = batches;
    e[12] = textures;
  };
  uint32_t index = 0;
  for (const AvatarAssetModel& model : assets.models) {
    if (&model != prop) {
      write_id(ids + 32 * index, model);
      write_entry(entries + 52 * index, model);
      ++index;
    }
  }
  if (!prop) {
    return;
  }
  const uint32_t record = cursor;
  const uint32_t skeleton =
      xe::align<uint32_t>(record + kAvatarPropRecordSize, 0x10);
  const uint32_t animation = skeleton + kAvatarSkeletonSize;
  const uint32_t animation_data = animation + uint32_t(kAvatarAnimationSize);
  cursor = animation_data + kAvatarPropAnimationDataSize;
  words(result)[1] = record;
  words(record)[0] = skeleton;
  write_id(record + 4, *prop);
  write_entry(record + 36, *prop);
  // The body's scale moves and scales the prop's root.
  write_skeleton(
      skeleton, skeleton + 0x10, assets.prop_skeleton, body.bones[0].data(),
      [&](size_t i, size_t k) { return i == 0 ? body.bones[0][k] : 1.0f; });
  if (assets.prop_animation.empty()) {
    return;
  }
  words(animation)[0x5988 / 4] = kAvatarPropAnimationDataSize;
  words(animation)[0x598C / 4] = animation_data;
  if (ReadAvatarAnimation(assets.prop_animation,
                          memory->TranslateVirtual(animation),
                          {memory->TranslateVirtual(animation_data),
                           kAvatarPropAnimationDataSize},
                          flip_animation, nullptr)) {
    words(record)[0x58 / 4] = animation;
  } else {
    XELOGW("Avatars: a prop's animation is malformed");
  }
}
}  // namespace

// Start/End
namespace {
// The coordinate mode the title initialized the avatar system with; 1, what
// titles that draw avatars themselves ask, unless it said otherwise.
std::atomic<uint32_t> avatar_coordinate_mode{1};
// The version the title initialized it with (0x81B4B238); 0 before.
std::atomic<uint32_t> avatar_version{0};
}  // namespace

dword_result_t XamAvatarInitialize_entry(
    dword_t version,           // 4 in the titles read so far
    dword_t coordinate_mode,   // 1 in games, 0 in the Avatar Editor
    dword_t processor_number,  // for thread creation?
    lpdword_t function_ptrs,   // 20b, 5 pointers
    lpdword_t unk5,            // data segment ptr
    dword_t unk6               // flags - 0x00300000, 0x30, etc
) {
  // xam keeps the mode (0x81A975E0) and hands assets and the skeleton out
  // in the other handedness when it isn't 1.
  avatar_coordinate_mode = coordinate_mode;
  avatar_version = version;
  XELOGI("Avatars: initialized as version {}, coordinate mode {}",
         uint32_t(version), uint32_t(coordinate_mode));
  if (kernel_state()->title_id() == kAvatarEditorID) {
    return X_STATUS_SUCCESS;
  }

  return cvars::allow_avatar_initialization ? X_STATUS_SUCCESS : ~0u;
}
DECLARE_XAM_EXPORT1(XamAvatarInitialize, kAvatars, kStub);

void XamAvatarShutdown_entry() {
  // Calls XMsgStartIORequestEx(0xf3,0x600002,0,0,0,0).
  // in 12611 its XamUnloadSysApp(0xf2,1)
}
DECLARE_XAM_EXPORT1(XamAvatarShutdown, kAvatars, kStub);

// Get & Set
dword_result_t XamAvatarGetManifestLocalUser_entry(
    dword_t user_index, pointer_t<X_AVATAR_METADATA> avatar_metadata_ptr,
    pointer_t<XAM_OVERLAPPED> overlapped_ptr) {
  auto run = [=](uint32_t& extended_error, uint32_t& length) {
    extended_error = X_ERROR_SUCCESS;
    length = 0;

    if (user_index >= XUserMaxUserCount) {
      extended_error = X_E_INVALIDARG;
      return X_ERROR_INVALID_PARAMETER;
    }

    if (!avatar_metadata_ptr) {
      extended_error = X_E_INVALIDARG;
      return X_ERROR_INVALID_PARAMETER;
    }

    const auto user_profile =
        kernel_state()->xam_state()->GetUserProfile(user_index);

    if (!user_profile) {
      extended_error = X_E_NO_SUCH_USER;
      return X_ERROR_FUNCTION_FAILED;
    }

    const uint32_t avatar_info_id =
        static_cast<uint32_t>(UserSettingId::XPROFILE_GAMERCARD_AVATAR_INFO_1);

    X_USER_PROFILE_SETTING avatar_info_setting_data = {};

    avatar_info_setting_data.user_index = static_cast<uint32_t>(user_index);
    avatar_info_setting_data.setting_id = avatar_info_id;
    avatar_info_setting_data.data.type = X_USER_DATA_TYPE::BINARY;
    avatar_info_setting_data.data.data.binary.size = kMaxUserDataSize;
    avatar_info_setting_data.data.data.binary.ptr = 0;

    uint32_t avatar_metadata_address = avatar_metadata_ptr.guest_address();

    kernel_state()->xam_state()->user_tracker()->GetUserSetting(
        user_profile->xuid(), kDashboardID, avatar_info_id,
        &avatar_info_setting_data, avatar_metadata_address);

    // A manifest saved by an earlier version of this emulator may have its
    // head before its body; the console's code reads the body at 0x120 and
    // took such an avatar for a male one. Put it right and save it back.
    if (avatar_info_setting_data.data.data.binary.ptr &&
        avatar_info_setting_data.data.data.binary.size >= kAvatarManifestSize &&
        PutAvatarBodyFirst(std::span<uint8_t>(
            kernel_state()->memory()->TranslateVirtual<uint8_t*>(
                avatar_metadata_ptr.guest_address()),
            kAvatarManifestSize))) {
      X_USER_PROFILE_SETTING setting_data = {};
      setting_data.user_index = static_cast<uint32_t>(user_index);
      setting_data.setting_id = avatar_info_id;
      setting_data.data.type = X_USER_DATA_TYPE::BINARY;
      setting_data.data.data.binary.size = uint32_t(kAvatarManifestSize);
      setting_data.data.data.binary.ptr = avatar_metadata_ptr.guest_address();
      const UserSetting setting(&setting_data);
      kernel_state()->xam_state()->user_tracker()->UpsertSetting(
          user_profile->xuid(), kDashboardID, &setting);
      XELOGI("Avatars: profile {:016X} avatar's body put before its head",
             user_profile->xuid());
    }

    // A profile without an avatar gets one made from its XUID, saved to the
    // profile as XamAvatarSetManifest saves one, so every title shows the
    // same avatar. GetUserSetting has moved avatar_metadata_address past the
    // setting.
    if (!avatar_info_setting_data.data.data.binary.ptr) {
      if (!cvars::allow_avatar_initialization ||
          !GenerateAvatarManifest(
              user_profile->xuid(), 0,
              std::span<uint8_t>(
                  kernel_state()->memory()->TranslateVirtual<uint8_t*>(
                      avatar_metadata_ptr.guest_address()),
                  kAvatarManifestSize))) {
        extended_error = X_E_FAIL;
        return X_ERROR_FUNCTION_FAILED;
      }
      X_USER_PROFILE_SETTING setting_data = {};
      setting_data.user_index = static_cast<uint32_t>(user_index);
      setting_data.setting_id = avatar_info_id;
      setting_data.data.type = X_USER_DATA_TYPE::BINARY;
      setting_data.data.data.binary.size = uint32_t(kAvatarManifestSize);
      setting_data.data.data.binary.ptr = avatar_metadata_ptr.guest_address();
      const UserSetting setting(&setting_data);
      kernel_state()->xam_state()->user_tracker()->UpsertSetting(
          user_profile->xuid(), kDashboardID, &setting);
      XELOGI(
          "Avatars: profile {:016X} had no avatar; it has a generated one "
          "now",
          user_profile->xuid());
    }

    return X_ERROR_SUCCESS;
  };

  if (!overlapped_ptr) {
    uint32_t extended_error, length;
    X_RESULT result = run(extended_error, length);

    return result == X_ERROR_SUCCESS ? result : extended_error;
  }

  kernel_state()->CompleteOverlappedDeferredEx(run, overlapped_ptr);
  return X_ERROR_IO_PENDING;
}
DECLARE_XAM_EXPORT1(XamAvatarGetManifestLocalUser, kAvatars, kStub);

dword_result_t XamAvatarGetManifestsByXuid_entry(
    dword_t user_index, dword_t xuid_count, lpqword_t xuid, dword_t unk,
    dword_t avatar_info_ptr, pointer_t<XAM_OVERLAPPED> overlapped_ptr) {
  // set unk4 to 0 or 0x80990001 after

  if (overlapped_ptr) {
    kernel_state()->CompleteOverlappedImmediate(overlapped_ptr,
                                                X_ERROR_SUCCESS);
    return X_ERROR_IO_PENDING;
  }

  return X_STATUS_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamAvatarGetManifestsByXuid, kAvatars, kStub)

dword_result_t XamAvatarGetAssetsResultSize_entry(
    dword_t avatar_component_mask, lpdword_t result_buffer_size_ptr,
    lpdword_t gpu_resource_buffer_size_ptr) {
  // Sizes that hold any avatar with these components (see XamAvatarGetAssets).
  uint32_t result_size = 0, gpu_size = 0;
  if (cvars::allow_avatar_initialization) {
    GetAvatarAssetsSizes(avatar_component_mask, &result_size, &gpu_size);
  }
  *result_buffer_size_ptr = result_size;
  *gpu_resource_buffer_size_ptr = gpu_size;

  return X_STATUS_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamAvatarGetAssetsResultSize, kAvatars, kSketchy);

dword_result_t XamAvatarGetAssets_entry(
    pointer_t<X_AVATAR_METADATA> avatar_metadata_ptr,
    dword_t avatar_component_mask, dword_t flags, lpdword_t result_buffer_ptr,
    lpdword_t gpu_resource_buffer_ptr,
    pointer_t<XAM_OVERLAPPED> overlapped_ptr) {
  if (!cvars::allow_avatar_initialization) {
    // 58410907 doesn't crash if we return failure.
    if (overlapped_ptr) {
      kernel_state()->CompleteOverlappedImmediateEx(
          overlapped_ptr, X_ERROR_FUNCTION_FAILED, X_E_FAIL, 0);
      return X_ERROR_IO_PENDING;
    }
    return X_STATUS_SUCCESS;
  }
  // The avatar's models from the system avatar asset pack. A title that
  // initialized the avatar system takes the result as given whether or not
  // the request succeeded (Kinect Sports, 4D5308C9, corrupts its heap
  // otherwise), so without the assets it's a valid result of nothing.
  std::vector<uint8_t> manifest(kAvatarManifestSize);
  if (avatar_metadata_ptr) {
    std::memcpy(manifest.data(),
                kernel_state()->memory()->TranslateVirtual(
                    avatar_metadata_ptr.guest_address()),
                manifest.size());
  }
  // Titles' custom assets in it, read now as the title has them.
  std::vector<std::vector<uint8_t>> custom_assets;
  for (const auto& [address, size] : GetAvatarManifestCustomAssets(manifest)) {
    const auto* data =
        kernel_state()->memory()->TranslateVirtual<const uint8_t*>(address);
    custom_assets.emplace_back(data, data + size);
  }
  const uint32_t component_mask = avatar_component_mask;
  const uint32_t result = result_buffer_ptr.guest_address();
  const uint32_t gpu = gpu_resource_buffer_ptr.guest_address();
  const bool flip = avatar_coordinate_mode != 1;
  // Titles that never initialized get the current skinning.
  const uint32_t version = avatar_version;
  const bool old_skinning = version != 0 && version < 3;
  // As XamAvatarLoadAnimation does.
  const bool flip_animation = flip && version > 1;
  auto run = [manifest, custom_assets, component_mask, result, gpu, flip,
              flip_animation,
              old_skinning](uint32_t& extended_error, uint32_t& length) {
    extended_error = X_ERROR_SUCCESS;
    length = 0;
    if (!result) {
      return X_ERROR_SUCCESS;
    }
    uint32_t result_size, gpu_size;
    GetAvatarAssetsSizes(component_mask, &result_size, &gpu_size);
    AvatarAssets assets;
    BuildAvatarAssets(manifest, component_mask, &assets, custom_assets);
    if (flip) {
      FlipAvatarAssetsHandedness(&assets);
    }
    XELOGI("Avatars: {} models for components {:08X}", assets.models.size(),
           component_mask);
    const float weight = xe::load_and_swap<float>(&manifest[4]);
    const float height = xe::load_and_swap<float>(&manifest[8]);
    const uint8_t body_type = GetAvatarManifestBodyType(manifest);
    const AvatarBodyScale body =
        GetAvatarBodyScale(weight, height, body_type, old_skinning);
    XELOGI(
        "Avatars: body type {}, height {}, weight {}: root scale {} {} {}, "
        "root position times {}, bone 19 scale {}, hips {} {} {}, "
        "arms {} {} {}",
        body_type, height, weight, body.bones[0][0], body.bones[0][1],
        body.bones[0][2], body.root_position[0], body.bones[19][0],
        body.bones[4][0], body.bones[4][1], body.bones[4][2], body.bones[26][0],
        body.bones[26][1], body.bones[26][2]);
    WriteAvatarAssetsResult(result, result_size, gpu, gpu_size, assets, flip,
                            flip_animation, body);
    return X_ERROR_SUCCESS;
  };
  if (overlapped_ptr) {
    kernel_state()->CompleteOverlappedDeferredEx(run, overlapped_ptr);
    return X_ERROR_IO_PENDING;
  }
  uint32_t extended_error, length;
  return run(extended_error, length);
}
DECLARE_XAM_EXPORT1(XamAvatarGetAssets, kAvatars, kSketchy);

dword_result_t XamAvatarSetCustomAsset_entry(
    dword_t buffer_size, lpdword_t asset_data_ptr, dword_t custom_color_count,
    lpdword_t custom_colors_ptr, dword_t unknown,  // 0 from XAvatar
    pointer_t<X_AVATAR_METADATA> avatar_metadata_ptr) {
  // A title's own avatar item (an STRB container) in place of the manifest's
  // in its slots; Kinect Sports dresses players for its sports this way
  // (empty clothes whose hiding templates hide the body under its outfits).
  if (!avatar_metadata_ptr || !asset_data_ptr || !buffer_size) {
    return X_E_INVALIDARG;
  }
  Memory* memory = kernel_state()->memory();
  std::vector<uint32_t> colors;
  for (uint32_t i = 0;
       custom_colors_ptr && i < std::min<uint32_t>(custom_color_count, 3);
       ++i) {
    colors.push_back(xe::load_and_swap<uint32_t>(
        memory->TranslateVirtual(custom_colors_ptr.guest_address() + 4 * i)));
  }
  const bool set = SetAvatarManifestCustomAsset(
      std::span<uint8_t>(memory->TranslateVirtual<uint8_t*>(
                             avatar_metadata_ptr.guest_address()),
                         kAvatarManifestSize),
      std::span<const uint8_t>(memory->TranslateVirtual<const uint8_t*>(
                                   asset_data_ptr.guest_address()),
                               buffer_size),
      asset_data_ptr.guest_address(), colors);
  if (!set) {
    XELOGW("Avatars: a title's custom avatar asset ({} bytes) wasn't usable",
           uint32_t(buffer_size));
  }
  return X_STATUS_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamAvatarSetCustomAsset, kAvatars, kStub)

dword_result_t XamAvatarSetManifest_entry(
    dword_t user_index, dword_t avatar_info_ptr,
    pointer_t<XAM_OVERLAPPED> overlapped_ptr) {
  auto run = [=](uint32_t& extended_error, uint32_t& length) {
    extended_error = X_ERROR_SUCCESS;
    length = 0;
    // Update and save settings.
    const auto& user_profile =
        kernel_state()->xam_state()->GetUserProfile(user_index);

    // Skip writing data about users with id != 0 they're not supported
    if (!user_profile) {
      extended_error = X_E_NO_SUCH_USER;
      return X_ERROR_FUNCTION_FAILED;
    }

    const uint32_t avatar_info_id =
        static_cast<uint32_t>(UserSettingId::XPROFILE_GAMERCARD_AVATAR_INFO_1);

    X_USER_PROFILE_SETTING setting_data;
    setting_data.user_index = static_cast<uint32_t>(user_index);
    setting_data.setting_id = avatar_info_id;
    setting_data.data.type = X_USER_DATA_TYPE::BINARY;
    setting_data.data.data.binary.size = kMaxUserDataSize;
    setting_data.data.data.binary.ptr = static_cast<uint32_t>(avatar_info_ptr);

    const UserSetting setting = UserSetting(&setting_data);

    kernel_state()->xam_state()->user_tracker()->UpsertSetting(
        user_profile->xuid(), kDashboardID, &setting);

    return X_STATUS_SUCCESS;
  };

  if (!overlapped_ptr) {
    uint32_t extended_error, length;
    X_RESULT result = run(extended_error, length);

    return result == X_ERROR_SUCCESS ? result : extended_error;
  }

  kernel_state()->CompleteOverlappedDeferredEx(run, overlapped_ptr);
  return X_ERROR_IO_PENDING;
}
DECLARE_XAM_EXPORT1(XamAvatarSetManifest, kAvatars, kStub);

dword_result_t XamAvatarGetMetadataRandom_entry(
    dword_t body_type, dword_t avatars_count,
    pointer_t<X_AVATAR_METADATA> avatar_metadata_ptr,
    pointer_t<XAM_OVERLAPPED> overlapped_ptr) {
  static std::atomic<uint64_t> counter = std::random_device()();
  if (avatar_metadata_ptr && cvars::allow_avatar_initialization) {
    for (uint32_t i = 0; i < avatars_count; ++i) {
      GenerateAvatarManifest(
          counter++ * 0x9E3779B97F4A7C15ull, body_type,
          std::span<uint8_t>(
              kernel_state()->memory()->TranslateVirtual<uint8_t*>(
                  avatar_metadata_ptr.guest_address() +
                  i * uint32_t(sizeof(X_AVATAR_METADATA))),
              kAvatarManifestSize));
    }
  }
  if (overlapped_ptr) {
    kernel_state()->CompleteOverlappedImmediate(overlapped_ptr,
                                                X_ERROR_SUCCESS);
    return X_ERROR_IO_PENDING;
  }

  return X_STATUS_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamAvatarGetMetadataRandom, kAvatars, kStub);

dword_result_t XamAvatarGetMetadataSignedOutProfileCount_entry(
    lpdword_t profile_count_ptr, pointer_t<XAM_OVERLAPPED> overlapped_ptr) {
  if (overlapped_ptr) {
    kernel_state()->CompleteOverlappedImmediate(overlapped_ptr,
                                                X_ERROR_SUCCESS);
    return X_ERROR_IO_PENDING;
  }

  return X_STATUS_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamAvatarGetMetadataSignedOutProfileCount, kAvatars, kStub);

dword_result_t XamAvatarGetMetadataSignedOutProfile_entry(
    dword_t profile_index, pointer_t<X_AVATAR_METADATA> avatar_metadata_ptr,
    pointer_t<XAM_OVERLAPPED> overlapped_ptr) {
  if (overlapped_ptr) {
    kernel_state()->CompleteOverlappedImmediate(overlapped_ptr,
                                                X_ERROR_SUCCESS);
    return X_ERROR_IO_PENDING;
  }

  return X_STATUS_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamAvatarGetMetadataSignedOutProfile, kAvatars, kStub);

dword_result_t XamAvatarManifestGetBodyType_entry(
    pointer_t<X_AVATAR_METADATA> avatar_metadata_ptr) {
  if (!avatar_metadata_ptr) {
    return static_cast<uint8_t>(X_AVATAR_BODY_TYPE::Male);
  }
  return GetAvatarManifestBodyType(std::span<const uint8_t>(
      kernel_state()->memory()->TranslateVirtual<const uint8_t*>(
          avatar_metadata_ptr.guest_address()),
      kAvatarManifestSize));
}
DECLARE_XAM_EXPORT1(XamAvatarManifestGetBodyType, kAvatars, kStub);

dword_result_t XamAvatarGetInstrumentation_entry(qword_t unk1, lpdword_t unk2) {
  /* Notes:
     - unk1 not used?
     - unk1 recieves values of 1, 2, and 6
     - mark implemented once confirmed first param not used and params named
  */
  if (unk2) {
    *unk2 = 0;
  }
  return 1;
}
DECLARE_XAM_EXPORT1(XamAvatarGetInstrumentation, kAvatars, kStub);

namespace {
// These calls answer with an HRESULT. With an overlapped they answer success
// once the request is on its way, not that it is pending as others do, and the
// overlapped gets the result (0x816A2CF0). The Avatar Editor takes anything
// else for a picture that can't be had.
dword_result_t CompleteAvatarCall(X_HRESULT result, uint32_t overlapped_ptr) {
  if (!overlapped_ptr) {
    return result;
  }
  kernel_state()->CompleteOverlappedImmediateEx(
      overlapped_ptr,
      XFAILED(result) ? X_ERROR_FUNCTION_FAILED : X_ERROR_SUCCESS, result, 0);
  return X_E_SUCCESS;
}

bool IsStoredAvatarItem(lpvoid_t asset_id_ptr) {
  if (!asset_id_ptr) {
    return false;
  }
  const uint8_t source =
      avatar_award::Source(asset_id_ptr.as<const uint8_t*>());
  return source == avatar_award::kSourceAward ||
         source == avatar_award::kSourceMarketplace;
}

// Gives the title a file of a stored item's package (0x8196AB10): *size_ptr is
// the buffer's size going in and the file's coming out.
X_HRESULT CopyStoredAvatarItemFile(lpvoid_t asset_id_ptr, uint32_t flags,
                                   std::string_view name, lpdword_t size_ptr,
                                   lpvoid_t buffer_ptr) {
  // Not to look among the stored items; the console is left with its servers.
  constexpr uint32_t kSkipStored = 0x200000;
  if (!size_ptr || !buffer_ptr) {
    return X_E_INVALIDARG;
  }
  std::vector<uint8_t> file;
  if ((flags & kSkipStored) ||
      !ReadStoredAvatarItemFile(asset_id_ptr.as<const uint8_t*>(), name,
                                &file)) {
    return X_HRESULT_FROM_WIN32(X_ERROR_FILE_NOT_FOUND);
  }
  if (file.size() > *size_ptr) {
    return X_HRESULT(0x8007000E);  // E_OUTOFMEMORY
  }
  std::memcpy(buffer_ptr.as<uint8_t*>(), file.data(), file.size());
  *size_ptr = uint32_t(file.size());
  return X_E_SUCCESS;
}
}  // namespace

dword_result_t XamAvatarGetAssetIcon_entry(
    lpvoid_t asset_id_ptr, dword_t flags, lpdword_t size_ptr,
    lpvoid_t buffer_ptr, pointer_t<XAM_OVERLAPPED> overlapped_ptr) {
  if (IsStoredAvatarItem(asset_id_ptr)) {
    return CompleteAvatarCall(
        CopyStoredAvatarItemFile(asset_id_ptr, flags, kStoredAvatarItemIcon,
                                 size_ptr, buffer_ptr),
        overlapped_ptr.guest_address());
  }
  // The pack's items have no pictures here.
  if (overlapped_ptr) {
    kernel_state()->CompleteOverlappedImmediate(overlapped_ptr,
                                                X_ERROR_SUCCESS);
    return X_ERROR_IO_PENDING;
  }

  return X_STATUS_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamAvatarGetAssetIcon, kAvatars, kSketchy);

dword_result_t XamAvatarGetAssetBinary_entry(
    lpvoid_t asset_id_ptr, dword_t flags, lpdword_t size_ptr,
    lpvoid_t buffer_ptr, pointer_t<XAM_OVERLAPPED> overlapped_ptr) {
  if (IsStoredAvatarItem(asset_id_ptr)) {
    return CompleteAvatarCall(
        CopyStoredAvatarItemFile(asset_id_ptr, flags, kStoredAvatarItemAsset,
                                 size_ptr, buffer_ptr),
        overlapped_ptr.guest_address());
  }
  if (overlapped_ptr) {
    kernel_state()->CompleteOverlappedImmediate(overlapped_ptr,
                                                X_ERROR_SUCCESS);
    return X_ERROR_IO_PENDING;
  }

  return X_STATUS_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamAvatarGetAssetBinary, kAvatars, kSketchy);

void XamAvatarGetInstalledAssetPackageDescription_entry(
    lpvoid_t asset_id_ptr, pointer_t<XCONTENT_DATA_INTERNAL> content_data_ptr) {
  // 0x816756D0: no device, for the caller to fill in.
  const XCONTENT_AGGREGATE_DATA content =
      GetStoredAvatarItemContent(asset_id_ptr.as<const uint8_t*>());
  XCONTENT_DATA_INTERNAL* content_data = content_data_ptr;
  std::memset(static_cast<void*>(content_data), 0,
              sizeof(XCONTENT_DATA_INTERNAL));
  content_data->content_type = content.content_type;
  content_data->set_file_name(content.file_name());
  content_data->title_id = content.title_id;
  XELOGD("Looking for avatar asset: {}", content.file_name());
}
DECLARE_XAM_EXPORT1(XamAvatarGetInstalledAssetPackageDescription, kAvatars,
                    kSketchy);

void XamAvatarSetMocks_entry() {
  // No-op.
}
DECLARE_XAM_EXPORT1(XamAvatarSetMocks, kAvatars, kStub);

// Animation
const static std::map<uint64_t, std::string> XAnimationTypeMap = {
    // Animation Generic Stand
    {0x0040000000030003, "Animation Generic Stand 0"},
    {0x0040000000040003, "Animation Generic Stand 1"},
    {0x0040000000050003, "Animation Generic Stand 2"},
    {0x0040000000270003, "Animation Generic Stand 3"},
    {0x0040000000280003, "Animation Generic Stand 4"},
    {0x0040000000290003, "Animation Generic Stand 5"},
    {0x00400000002A0003, "Animation Generic Stand 6"},
    {0x00400000002B0003, "Animation Generic Stand 7"},
    // Animation Idle
    {0x0040000000130001, "Animation Male Idle Looks Around"},
    {0x0040000000140001, "Animation Male Idle Stretch"},
    {0x0040000000150001, "Animation Male Idle Shifts Weight"},
    {0x0040000000260001, "Animation Male Idle Checks Hand"},
    {0x0040000000090002, "Animation Female Idle Check Nails"},
    {0x00400000000A0002, "Animation Female Idle Looks Around"},
    {0x00400000000B0002, "Animation Female Idle Shifts Weight"},
    {0x00400000000C0002, "Animation Female Idle Fixes Shoe"},
};

// https://github.com/xenia-canary/xenia-canary/commit/212c99eee2724de15f471148d10197d89794ff32
dword_result_t XamAvatarLoadAnimation_entry(
    lpqword_t asset_id_ptr, dword_t flags, lpvoid_t output,
    pointer_t<XAM_OVERLAPPED> overlapped_ptr) {
  // The stub sends message 0x60000F to avatarcore, which reads the animation
  // from the asset pack into the title's animation object (0x81968390).
  std::string name;
  if (asset_id_ptr && XAnimationTypeMap.contains(*asset_id_ptr)) {
    name = XAnimationTypeMap.at(*asset_id_ptr);
  } else if (asset_id_ptr) {
    name = fmt::format("{:016X}", static_cast<uint64_t>(*asset_id_ptr));
  }
  // The stub (0x81674D48) checks no argument and avatarcore uses them as
  // they are; without an ID or an object the title is told success with
  // nothing written, as before.
  X_HRESULT result = X_E_SUCCESS;
  if (asset_id_ptr && output) {
    uint8_t* animation = output.as<uint8_t*>();
    const uint32_t room = xe::load_and_swap<uint32_t>(animation + 0x5988);
    const uint32_t data_ptr = xe::load_and_swap<uint32_t>(animation + 0x598C);
    // xam turns the tracks round for any coordinate mode but 1, from
    // version 2 on (0x81977310).
    const bool flip = avatar_version > 1 && avatar_coordinate_mode != 1;
    AvatarAnimationInfo info;
    if (data_ptr &&
        LoadAvatarAnimation(
            reinterpret_cast<const uint8_t*>(asset_id_ptr.host_address()),
            animation,
            {kernel_state()->memory()->TranslateVirtual<uint8_t*>(data_ptr),
             room},
            flip, &info)) {
      XELOGI(
          "Avatars: animation {}: {:X} bytes of room {:X}, tracks {}, {} and "
          "{}, {} pairs{}",
          name, info.size, room, info.tracks[0], info.tracks[1], info.tracks[2],
          info.pairs, flip ? ", flipped" : "");
      result = X_E_SUCCESS;
    } else if (!info.found) {
      // The console's system pack holds every stock animation; a pack here
      // may be missing or a disc's copy, with no system files installed. The
      // title is told it has the animation, with nothing in it, so it keeps
      // its avatar renderer (4D53093B and the dashboard give it up when one
      // fails).
      XELOGW("Avatars: animation {} is not in the avatar pack", name);
      result = X_E_SUCCESS;
    } else {
      XELOGW(
          "Avatars: animation {} of {:X} bytes does not fit room {:X} or "
          "is malformed",
          name, info.size, room);
      result = X_E_FAIL;
    }
  }
  if (overlapped_ptr) {
    kernel_state()->CompleteOverlappedImmediateEx(
        overlapped_ptr,
        XFAILED(result) ? X_ERROR_FUNCTION_FAILED : X_ERROR_SUCCESS, result, 0);
    return X_ERROR_IO_PENDING;
  }
  return result;
}
DECLARE_XAM_EXPORT1(XamAvatarLoadAnimation, kAvatars, kSketchy);

dword_result_t XamAvatarGenerateMipMaps_entry(
    lpdword_t avatar_assets_ptr, dword_t flags, dword_t buffer_size,
    lpdword_t mip_map_buffer_ptr, pointer_t<XAM_OVERLAPPED> overlapped_ptr) {
  if (overlapped_ptr) {
    kernel_state()->CompleteOverlappedImmediate(overlapped_ptr,
                                                X_ERROR_SUCCESS);
    return X_ERROR_IO_PENDING;
  }

  return X_STATUS_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamAvatarGenerateMipMaps, kAvatars, kStub);

// Enum
namespace {
// The enumeration XamAvatarBeginEnumAssets starts: the installed pack's items
// that pass its filter, in the pack's order, then the user's awards and the
// items bought for avatars.
struct AvatarAssetEnumeration {
  std::mutex mutex;
  bool active = false;
  uint32_t max_count = 0;
  uint32_t slots = 0;
  uint8_t gender = 0;
  uint32_t flags = 0;
  uint32_t next = 0;
  // The records of the stored items, and the next one to give.
  std::vector<std::array<uint8_t, kAvatarEnumRecordSize>> stored;
  size_t next_stored = 0;
};
AvatarAssetEnumeration avatar_asset_enumeration;

// The items XamAvatarBeginEnumAssets lists after the pack's.
std::vector<std::array<uint8_t, kAvatarEnumRecordSize>> ListStoredAvatarRecords(
    uint32_t user_index, uint32_t slots, uint8_t gender, uint32_t flags) {
  std::vector<std::array<uint8_t, kAvatarEnumRecordSize>> records;
  std::array<uint8_t, kAvatarEnumRecordSize> record;
  auto installed_item = [](const StoredAvatarItem& item) {
    return avatar_award::InstalledItem{true, item.subcategory, item.colorizable,
                                       item.skeleton_mask, item.name};
  };
  // Awards (0x81980C28): what the user's profile has of every title it played,
  // the running one first, earned or not.
  const auto user = kernel_state()->xam_state()->GetUserProfile(user_index);
  if (user) {
    const auto* user_tracker = kernel_state()->xam_state()->user_tracker();
    auto titles = user_tracker->GetPlayedTitles(user->xuid());
    std::ranges::stable_partition(titles, [](const TitleInfo& title) {
      return title.id == kernel_state()->title_id();
    });
    for (const TitleInfo& title : titles) {
      for (const auto& award :
           user_tracker->GetUserTitleAvatarAwards(user->xuid(), title.id)) {
        StoredAvatarItem item;
        const bool installed =
            award.size() >= sizeof(X_XDBF_GPD_AVATAR_AWARD) &&
            GetStoredAvatarItem(
                reinterpret_cast<const X_XDBF_GPD_AVATAR_AWARD*>(award.data())
                    ->asset_id,
                &item);
        if (avatar_award::WriteAwardEnumRecord(
                award, slots, gender, flags, title.id, title.title_name,
                installed ? installed_item(item)
                          : avatar_award::InstalledItem(),
                record.data())) {
          records.push_back(record);
        }
      }
    }
  }
  // What was bought (0x81980548).
  for (const StoredAvatarItem& item : ListStoredAvatarItems()) {
    if (avatar_award::WriteStoredItemEnumRecord(
            item.asset_id.data(), slots, gender, flags, installed_item(item),
            record.data())) {
      records.push_back(record);
    }
  }
  return records;
}
}  // namespace

dword_result_t XamAvatarBeginEnumAssets_entry(
    dword_t user_index, dword_t max_count, dword_t slots, dword_t gender,
    dword_t flags, pointer_t<XAM_OVERLAPPED> overlapped_ptr) {
  if (user_index >= XUserMaxUserCount && user_index != XUserIndexNone) {
    return CompleteAvatarCall(X_E_INVALIDARG, overlapped_ptr.guest_address());
  }
  const AvatarAssetPack* pack = AvatarAssetPack::Get();
  auto stored =
      ListStoredAvatarRecords(user_index, slots, uint8_t(gender), flags);
  XELOGI("Avatars: listing items for slots {:X}, {} of them stored",
         uint32_t(slots), stored.size());
  {
    AvatarAssetEnumeration& e = avatar_asset_enumeration;
    std::lock_guard<std::mutex> lock(e.mutex);
    e.active = (pack && !pack->records().empty()) || !stored.empty();
    e.max_count = max_count;
    e.slots = slots;
    e.gender = uint8_t(gender);
    e.flags = flags;
    e.next = 0;
    e.stored = std::move(stored);
    e.next_stored = 0;
  }
  return CompleteAvatarCall(X_E_SUCCESS, overlapped_ptr.guest_address());
}
DECLARE_XAM_EXPORT1(XamAvatarBeginEnumAssets, kAvatars, kSketchy);

dword_result_t XamAvatarEnumAssets_entry(
    lpvoid_t records_ptr, lpdword_t count_ptr,
    pointer_t<XAM_OVERLAPPED> overlapped_ptr) {
  if (!count_ptr) {
    return CompleteAvatarCall(X_E_INVALIDARG, overlapped_ptr.guest_address());
  }
  const AvatarAssetPack* pack = AvatarAssetPack::Get();
  const uint32_t language = uint32_t(xeGetLanguage(false));
  const uint32_t wanted = *count_ptr;
  uint32_t count = 0;
  {
    AvatarAssetEnumeration& e = avatar_asset_enumeration;
    std::lock_guard<std::mutex> lock(e.mutex);
    if (wanted > e.max_count) {
      return CompleteAvatarCall(X_E_INVALIDARG, overlapped_ptr.guest_address());
    }
    uint8_t* records = records_ptr.as<uint8_t*>();
    if (records) {
      std::memset(records, 0, wanted * kAvatarEnumRecordSize);
    }
    while (e.active && pack && records && count < wanted &&
           e.next < pack->records().size()) {
      const uint32_t index = e.next++;
      if (pack->MatchesEnumFilter(index, e.slots, e.gender, e.flags)) {
        pack->WriteEnumRecord(index, language, e.flags & 1,
                              records + count * kAvatarEnumRecordSize);
        ++count;
      }
    }
    while (e.active && records && count < wanted &&
           e.next_stored < e.stored.size()) {
      std::memcpy(records + count * kAvatarEnumRecordSize,
                  e.stored[e.next_stored++].data(), kAvatarEnumRecordSize);
      ++count;
    }
  }
  *count_ptr = count;
  // Nothing left ends a title's loop whether it tests the count or the
  // result.
  return CompleteAvatarCall(count ? X_E_SUCCESS : X_E_NO_MORE_FILES,
                            overlapped_ptr.guest_address());
}
DECLARE_XAM_EXPORT1(XamAvatarEnumAssets, kAvatars, kSketchy);

dword_result_t XamAvatarEndEnumAssets_entry(
    pointer_t<XAM_OVERLAPPED> overlapped_ptr) {
  {
    AvatarAssetEnumeration& e = avatar_asset_enumeration;
    std::lock_guard<std::mutex> lock(e.mutex);
    e.active = false;
    e.max_count = 0;
    e.slots = 0;
    e.gender = 0;
    e.flags = 0;
    e.next = 0;
    e.stored.clear();
    e.next_stored = 0;
  }
  return CompleteAvatarCall(X_E_SUCCESS, overlapped_ptr.guest_address());
}
DECLARE_XAM_EXPORT1(XamAvatarEndEnumAssets, kAvatars, kSketchy);

// Other
dword_result_t XamAvatarWearNow_entry(
    qword_t unk1, lpdword_t unk2, pointer_t<XAM_OVERLAPPED> overlapped_ptr) {
  X_RESULT result = X_ERROR_SUCCESS;
  if (kernel_state()->title_id() == kAvatarEditorID) {
    /*
      - ops
    XamSendMessageToLoadedApps(0xffffffff8000000e,0xffffffff80050018,lVar5);
    XNotifyBroadcast(0xffffffff80050018,lVar5);
    if (overlapped_ptr) {
      XMsgCompleteIORequest(overlapped_ptr,0,0,0);
    }
    */
  } else {
    // buffer_ptr = concat(unk1, *unk2);
    //  XMsgStartIORequestEx(0xf3,0x600018,overlapped_ptr,&buffer_ptr,0x14,0);
    if (overlapped_ptr) {
      kernel_state()->CompleteOverlappedImmediate(overlapped_ptr, result);
      return X_ERROR_IO_PENDING;
    }
  }
  return result;
}
DECLARE_XAM_EXPORT1(XamAvatarWearNow, kAvatars, kStub);

dword_result_t XamAvatarReinstallAwardedAsset_entry(lpstring_t string_out_ptr,
                                                    dword_t string_size,
                                                    lpdword_t unk_ptr) {
  return X_ERROR_SUCCESS;
}
DECLARE_XAM_EXPORT1(XamAvatarReinstallAwardedAsset, kAvatars, kStub);

}  // namespace xam
}  // namespace kernel
}  // namespace xe

DECLARE_XAM_EMPTY_REGISTER_EXPORTS(Avatar);
