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

#ifndef XENIA_KERNEL_XAM_AVATAR_ASSETS_H_
#define XENIA_KERNEL_XAM_AVATAR_ASSETS_H_

#include <array>
#include <cstdint>
#include <mutex>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace xe {
namespace kernel {
namespace xam {

// The avatar asset pack's table of contents, AvatarAssetPack.toc, from the
// system avatar package (FFFE07DF00000002) or a disc's copy of it. A 0x28-byte
// header, then 0xF8-byte records, one per asset. An asset ID's high 16 bits
// are its record's index, the low 16 bits its gender.
class AvatarAssetPack {
 public:
  struct Record {
    // The avatar slots it fills: 1 head, 2 body, 4 hair, 8 shirt, 0x10
    // trousers, 0x20 shoes, ...; facial features from 0x2000.
    uint32_t slots = 0;
    // 1 male, 2 female, 3 both.
    uint8_t gender = 0;
    // Whom it is styled for, as gender; 0 anyone. Hair and faces fit both
    // bodies, but most are meant for one.
    uint8_t style = 0;
    // Bit 0: offered in the avatar editor (not a hat variant of a hairstyle).
    uint8_t flags = 0;
    uint32_t subcategory = 0;
    // An asset it goes with: a clothing item's hiding template (slots
    // 0x1000000), a hairstyle's hat variant (slots 4).
    uint32_t linked_slots = 0;
    uint32_t linked_index = 0;
    // The asset's STRB container in the table, 0 if this pack lacks it.
    uint32_t strb_offset = 0;
    uint32_t strb_size = 0;
    // From the STRB metadata: 1 component, 2 texture, 3 shape override, 4
    // animation; and the details (for textures, the facial feature kind).
    int32_t type = 0;
    uint32_t details = 0;
  };

  // The pack, loaded on first use from avatar_asset_pack_path or the running
  // title's disc. Null if there's none.
  static const AvatarAssetPack* Get();
  // The package among the installed system files, read on first use; null if
  // there's none. Only for assets the pack in use has no data for.
  static const AvatarAssetPack* GetFromSystemFiles();

  const std::vector<Record>& records() const { return records_; }
  const Record* GetRecord(uint32_t index) const {
    return index < records_.size() && records_[index].strb_offset
               ? &records_[index]
               : nullptr;
  }
  std::string GetName(uint32_t index) const;
  // The 8 bytes every asset ID of the pack has after its first word.
  const uint8_t* id_namespace() const { return &toc_[0x10]; }

  // The data of a record's first STRB block of the type (2 texture, 3 model,
  // 7 color table), decompressed.
  bool ReadBlock(uint32_t index, uint32_t block_id,
                 std::vector<uint8_t>* out) const;
  // A model's GPU data size (its header's total), for result sizes.
  uint32_t GetModelGpuSize(uint32_t index) const;

  // Whether a record passes XamAvatarBeginEnumAssets' filter, as the
  // console's xam tests it: a slot mask, a gender mask and flags (2 also
  // lists records the editor does not offer, 4 and 8 match the slots and the
  // gender exactly, 0x10 tests the record's second gender byte).
  bool MatchesEnumFilter(uint32_t index, uint32_t slots, uint8_t gender,
                         uint32_t flags) const;
  // The record as XamAvatarEnumAssets lists it (kAvatarEnumRecordSize
  // bytes), with its name in the language (XLanguage) if with_name.
  void WriteEnumRecord(uint32_t index, uint32_t language, bool with_name,
                       uint8_t* out) const;

 private:
  bool Load(std::vector<uint8_t> toc);
  bool FindBlock(uint32_t index, uint32_t block_id, size_t* offset,
                 size_t* length) const;

  std::vector<uint8_t> toc_;
  size_t header_size_ = 0x28;
  size_t record_size_ = 0xF8;
  std::vector<Record> records_;
  mutable std::mutex gpu_sizes_mutex_;
  mutable std::vector<uint32_t> gpu_sizes_;
};

// A bone of a skeleton as titles are handed it: its place in the hierarchy
// (0xFF none) and its bind pose in model and parent space.
struct AvatarBone {
  uint8_t parent;
  uint8_t first_child;
  uint8_t next_sibling;
  float model_position[3];
  float model_rotation[4];
  float local_position[3];
  float local_rotation[4];
};
// The avatar skeleton titles render with.
extern const std::array<AvatarBone, 71> kAvatarSkeleton;
// Room for this many is in every skeleton handed out.
constexpr uint32_t kAvatarMaxBones = 72;

// The slot of what an avatar holds: a prop, with a skeleton of its own.
constexpr uint32_t kAvatarSlotProp = 0x1000;
// What a prop adds to the result: its record, skeleton, animation object and
// the animation's data.
constexpr uint32_t kAvatarPropRecordSize = 0x5C;
constexpr uint32_t kAvatarSkeletonSize = 0x1B10;
constexpr uint32_t kAvatarPropAnimationDataSize = 0x28000;
constexpr uint32_t kAvatarPropSize = kAvatarPropRecordSize +
                                     kAvatarSkeletonSize + 0x5990 +
                                     kAvatarPropAnimationDataSize;

// An avatar's component models as XamAvatarGetAssets returns them. Addresses
// in textures and batches are offsets into gpu_data.
struct AvatarAssetModel {
  uint32_t slots = 0;
  // The asset ID and the custom colors from the manifest.
  std::array<uint8_t, 16> asset_id = {};
  std::array<uint32_t, 3> custom_colors = {};
  // The model header's first 7 words (sizes, mesh and texture counts).
  std::array<uint32_t, 7> header = {};
  // Its texture data, vertex and index buffers in gpu_data.
  uint32_t gpu_offset = 0;
  uint32_t vb_offset = 0;
  uint32_t ib_offset = 0;
  // {format, width, height, size, 0, slice size, 0, 1, slices, address, 0}.
  std::vector<std::array<uint32_t, 11>> textures;
  // A draw batch per mesh, big-endian: +0 pass, +4 draw records (texture
  // bindings and color parameters), +484 triangle count, +488 vertex count,
  // +492 UV sets, +496 vertex stride, +500 2, +504 VB, +508 IB.
  std::vector<std::array<uint8_t, 512>> batches;
};

struct AvatarAssets {
  std::vector<AvatarAssetModel> models;
  std::vector<uint8_t> gpu_data;
  // With a prop among the models: its skeleton, and the animation it comes
  // with (an STRB animation block) if any.
  std::vector<AvatarBone> prop_skeleton;
  std::vector<uint8_t> prop_animation;
};

// The avatar manifest (X_AVATAR_METADATA) is 1000 bytes.
constexpr size_t kAvatarManifestSize = 1000;
// XamAvatarEnumAssets lists items in records of 0x2C4 bytes: +0 the asset
// ID, +0x10 its slots, +0x14 and +0x15 its gender bytes, +0x18 its flags,
// +0x1C its colors, +0xC0 its subcategory, +0xC4 the asset it goes with,
// +0xE4 its name (64 UTF-16 characters), +0x164 its STRB container's offset
// and size, +0x2C0 the pack's version bit.
constexpr size_t kAvatarEnumRecordSize = 0x2C4;

// Builds an avatar's models with the components in component_mask. The
// manifest's custom assets (see SetAvatarManifestCustomAsset) are given in
// the order GetAvatarManifestCustomAssets lists them.
bool BuildAvatarAssets(
    std::span<const uint8_t> manifest, uint32_t component_mask,
    AvatarAssets* out,
    std::span<const std::vector<uint8_t>> custom_assets = {});
// Puts a title's own item (an STRB container, at a guest address that stays
// valid) in the manifest in place of the components sharing its slots, with
// up to 3 tint colors (ARGB).
bool SetAvatarManifestCustomAsset(std::span<uint8_t> manifest,
                                  std::span<const uint8_t> strb,
                                  uint32_t address,
                                  std::span<const uint32_t> colors);
// The guest addresses and sizes of a manifest's custom assets.
std::vector<std::pair<uint32_t, uint32_t>> GetAvatarManifestCustomAssets(
    std::span<const uint8_t> manifest);
// Turns built assets to the other handedness, as the console's xam hands
// them to titles that initialized the avatar system with a coordinate mode
// other than 1 (the 360's Avatar Editor asks 0): each vertex's z and its
// normal's z negated. The vertex flip follows Kixenia
// (github.com/davicarlos/kixenia, src/xenia/kernel/xam/xam_avatar_assets.cc).
void FlipAvatarAssetsHandedness(AvatarAssets* assets);
// What an avatar's height and weight do to the skeleton titles are handed,
// as the console's xam works it out (0x81975C00): a scale for each bone
// (x, y, z, w) and a factor for the root bone's local position. All ones for
// an avatar of height 0 and weight 0.
struct AvatarBodyScale {
  std::array<std::array<float, 4>, 72> bones;
  std::array<float, 4> root_position;
};
// weight and height as the manifest holds them (+4 and +8, -1 to 1), the
// body type (1 male, 2 female; anything else gets the height only), and
// whether the title initialized with a version below 3 (older skinning,
// other thinner tables).
AvatarBodyScale GetAvatarBodyScale(float weight, float height,
                                   uint8_t body_type, bool old_skinning);

// A title's animation object as XamAvatarLoadAnimation fills it.
constexpr size_t kAvatarAnimationSize = 0x5990;
struct AvatarAnimationInfo {
  // Whether the pack has the animation.
  bool found = false;
  // The data's size; also set when it does not fit.
  uint32_t size = 0;
  // The counts of the three track lists and of the pairs.
  std::array<uint32_t, 3> tracks = {};
  uint32_t pairs = 0;
};
// Fills a title's animation object (kAvatarAnimationSize bytes, big-endian)
// with the pack's animation asset id (16 bytes), as the console's xam does:
// the header fields and the track tables, and the data copied into data, the
// buffer the object names at +0x598C with its room at +0x5988. flip turns
// the tracks to the other handedness, for titles whose coordinate mode is
// not 1. False if the pack has no such animation, it does not fit or it is
// malformed.
bool LoadAvatarAnimation(const uint8_t* id, uint8_t* animation,
                         std::span<uint8_t> data, bool flip,
                         AvatarAnimationInfo* info);
// The same from an STRB container's animation block.
bool ReadAvatarAnimation(std::span<const uint8_t> block, uint8_t* animation,
                         std::span<uint8_t> data, bool flip,
                         AvatarAnimationInfo* info);
// The result and GPU data sizes that hold any avatar's components in the mask.
void GetAvatarAssetsSizes(uint32_t component_mask, uint32_t* result_size,
                          uint32_t* gpu_size);
// 1 male, 2 female.
uint8_t GetAvatarManifestBodyType(std::span<const uint8_t> manifest);
// Manifests written by earlier versions of this emulator had the head at 0x120
// and the body at 0x140; the console keeps the body at 0x120 and the head at
// 0x140. Swaps such a manifest's two records. True if it did.
bool PutAvatarBodyFirst(std::span<uint8_t> manifest);
// A random avatar of the pack's editor items, each kind with the console's
// chance of being worn: body_type 1 male, 2 female, anything else either.
bool GenerateAvatarManifest(uint64_t seed, uint32_t body_type,
                            std::span<uint8_t> manifest);

// An avatar's contents as a manifest holds them, for editing.
struct AvatarDescription {
  // 1 male, 2 female.
  uint8_t gender = 1;
  // From -1 to 1 (see GetAvatarBodyScale).
  float height = 0.0f;
  float weight = 0.0f;
  // Pack record indices of its items: hair, clothes, accessories and facial
  // features (the head and the body are implied).
  std::vector<uint32_t> items;
  // Skin, hair, lips, eyes, eyebrows, eye shadow, facial hair, face paint 1
  // and 2 (ARGB).
  std::array<uint32_t, 9> colors = {};
};

bool ReadAvatarManifest(std::span<const uint8_t> manifest,
                        AvatarDescription* avatar);
bool WriteAvatarManifest(const AvatarDescription& avatar,
                         std::span<uint8_t> manifest);
bool RandomizeAvatar(uint64_t seed, uint32_t body_type,
                     AvatarDescription* avatar);
// Puts an item on, taking off the ones sharing a slot with it (an outfit
// replaces the top and bottoms, new eyes the old ones).
void SetAvatarItem(AvatarDescription* avatar, uint32_t index);
// Takes off the items occupying any of the slots.
void RemoveAvatarItems(AvatarDescription* avatar, uint32_t slots);
// The pack's avatar editor items with exactly one of these slot masks, for
// the gender, in the pack's order.
std::vector<uint32_t> GetAvatarEditorItems(std::span<const uint32_t> slots,
                                           uint8_t gender);

// One slice of a result texture ({format, width, height, ..., address} with
// the address in gpu_data) as RGBA8, from its GPU layout.
bool DecodeAvatarTexture(const AvatarAssets& assets,
                         const std::array<uint32_t, 11>& texture,
                         uint32_t slice, std::vector<uint32_t>* rgba);

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_AVATAR_ASSETS_H_
