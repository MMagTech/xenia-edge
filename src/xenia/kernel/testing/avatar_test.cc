/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "xenia/base/math.h"
#include "xenia/base/memory.h"
#include "xenia/kernel/xam/avatar_animation.h"
#include "xenia/kernel/xam/avatar_assets.h"
#include "xenia/kernel/xam/avatar_manifest.h"
#include "xenia/kernel/xam/avatar_pack.h"
#include "xenia/kernel/xam/avatar_skeleton.h"

#include "third_party/catch/include/catch.hpp"

namespace {

using namespace xe::kernel::xam;
using xe::X_HRESULT;
using xe::X_RESULT;
using xe::XLanguage;

class BitWriter {
 public:
  void Write(uint32_t value, uint32_t width) {
    for (uint32_t i = 0; i < width; ++i, ++position_) {
      data_.resize(position_ / 8 + 1);
      data_[position_ / 8] |= ((value >> i) & 1) << (position_ % 8);
    }
  }
  void WriteFloat(float value) { Write(std::bit_cast<uint32_t>(value), 32); }
  void WriteLattice(float scale, std::array<float, 3> origin, uint32_t bits) {
    WriteFloat(scale);
    for (const float value : origin) {
      WriteFloat(value);
    }
    for (size_t i = 0; i < 3; ++i) {
      Write(bits, 6);
    }
  }
  const std::vector<uint8_t>& data() const { return data_; }

 private:
  std::vector<uint8_t> data_;
  size_t position_ = 0;
};

void AppendBlock(std::vector<uint8_t>& container, AvatarBlockType type,
                 std::span<const uint8_t> data) {
  container.push_back(uint8_t(type));
  for (uint32_t i = 0; i < 4; ++i) {
    container.push_back(uint8_t(data.size() >> (8 * i)));
  }
  container.insert(container.end(), 4, 0);
  container.insert(container.end(), data.begin(), data.end());
}

// Little-endian, with 1-byte types and 4-byte lengths and no alignment.
std::vector<uint8_t> MakeContainer() {
  std::vector<uint8_t> container(26);
  std::memcpy(container.data(), "STRB", 4);
  container[5] = 1;
  container[22] = 1;
  container[23] = 4;
  return container;
}

// As a chunk whose LZX data isn't compressed.
std::vector<uint8_t> MakeChunk(std::span<const uint8_t> data) {
  const uint32_t size = uint32_t(data.size());
  const uint32_t padded_size = xe::round_up(size, 2u);
  constexpr uint32_t kHeaderSize = 2 * sizeof(uint16_t) + 3 * sizeof(uint32_t);
  BitWriter writer;
  writer.Write(kHeaderSize + padded_size, 32);
  writer.Write(0, 32);
  writer.Write(size, 32);
  // The type and size of the block, then the last three offsets.
  writer.Write(0x3000 | size >> 12, 16);
  writer.Write((size & 0xFFF) << 4, 16);
  for (uint32_t i = 0; i < 3; ++i) {
    writer.Write(1, 32);
  }
  std::vector<uint8_t> chunk = writer.data();
  chunk.insert(chunk.end(), data.begin(), data.end());
  chunk.resize(chunk.size() + padded_size - size);
  return chunk;
}

std::vector<uint8_t> MakeAsset(X_AVATAR_BODY_TYPE gender,
                               X_BINARY_ASSET_TYPE type, uint32_t details,
                               std::span<const uint8_t> colors = {}) {
  X_ASSET_METADATA metadata = {};
  metadata.metadata_version = 2;
  metadata.gender = gender;
  metadata.type = type;
  metadata.asset_type_details = details;
  metadata.skeleton_version = X_SKELETON_VERSION::Natal;
  std::vector<uint8_t> container = MakeContainer();
  AppendBlock(container, AvatarBlockType::kMetadataV2,
              {reinterpret_cast<const uint8_t*>(&metadata), sizeof(metadata)});
  if (!colors.empty()) {
    AppendBlock(container, AvatarBlockType::kColorTable, colors);
  }
  return container;
}

// A bone at x 1 turned by a quarter around x, and one that isn't 2 further on
// z.
std::vector<uint8_t> MakeRotatedSkeleton() {
  BitWriter writer;
  writer.Write(2, 32);
  writer.WriteLattice(1.0f / AvatarLattice::kSteps[2], {1.0f, 0.0f, 0.0f}, 2);
  // Rotations are the axis times half the angle.
  writer.WriteLattice(std::numbers::pi_v<float> / 8.0f, {0.0f, 0.0f, 0.0f}, 1);
  const auto write_bone = [&](uint32_t parent, uint32_t z, uint32_t rotation) {
    writer.Write(parent, 8);
    writer.Write(0, 4);
    writer.Write(z, 2);
    writer.Write(rotation, 3);
  };
  write_bone(0xFF, 0, 1);
  write_bone(0, 2, 0);
  return writer.data();
}

// A single vertex that follows |bone|, drawn with |colors| as shader
// parameters.
std::vector<uint8_t> MakeModel(uint8_t bone, std::array<float, 3> position,
                               std::span<const uint32_t> colors = {}) {
  BitWriter model;
  model.Write(0, 32);
  model.Write(sizeof(X_AVATAR_VERTEX), 32);
  model.Write(0, 32);
  model.Write(sizeof(X_AVATAR_VERTEX), 32);
  model.Write(0, 32);
  model.Write(1, 32);  // draws
  for (uint32_t i = 0; i < 6; ++i) {
    model.Write(0, 32);
  }
  model.Write(0, 32);
  model.Write(0, 32);
  model.Write(32, 32);  // the vertices, in bits
  for (uint32_t i = 0; i < 5; ++i) {
    model.Write(0, 32);
  }
  model.Write(0, 8);
  for (const uint32_t id : colors) {
    model.Write(X_AVATAR_SHADER_PARAMETER::kTypeColor, 32);
    model.Write(id, 32);
    for (uint32_t i = 0; i < 4; ++i) {
      model.WriteFloat(0.0f);
    }
  }
  model.Write(1, 32);  // no more parameters
  model.WriteLattice(1.0f, position, 0);
  for (const uint32_t base : {0u, 0xFF000000u, uint32_t(bone) << 24, 0u}) {
    model.Write(base, 32);
    model.Write(0, 32);
  }
  model.Write(0, 6);  // aligned again
  model.Write(0, 32);
  model.Write(0, 32);
  model.Write(1, 32);  // no seams
  model.Write(0, 32);
  model.Write(0, 32);
  return model.data();
}

// Puts the only vertex of the part |slots| and |index| at |height|.
std::vector<uint8_t> MakeShapeOverrides(uint32_t slots, uint16_t index,
                                        float height) {
  BitWriter overrides;
  const auto write_header = [&](uint32_t count, uint32_t buffer_size) {
    overrides.Write(count, 32);
    overrides.Write(buffer_size, 32);
    overrides.Write(slots, 32);
    overrides.Write(index, 16);
    overrides.Write(0, 16);
    for (uint32_t i = 0; i < 4; ++i) {
      overrides.Write(0, 32);
    }
  };
  write_header(0, 0);  // triangles to hide
  write_header(1, sizeof(X_AVATAR_VERTEX));
  overrides.WriteLattice(1.0f, {0.0f, height, 0.0f}, 0);
  for (uint32_t i = 0; i < 8; ++i) {
    overrides.Write(0, 32);
  }
  return overrides.data();
}

X_AVATAR_COMPONENT MakeComponent(uint32_t slots, uint16_t index) {
  X_AVATAR_COMPONENT component = {};
  component.id.slots = slots;
  component.id.index = index;
  component.slots = uint16_t(slots);
  return component;
}

std::vector<uint32_t> WornIndices(const X_AVATAR_METADATA& manifest) {
  std::vector<uint32_t> indices;
  for (const X_AVATAR_COMPONENT& component : manifest.worn) {
    if (component.id.slots) {
      indices.push_back(component.id.index);
    }
  }
  return indices;
}

TEST_CASE("Avatar bit reader", "[avatar]") {
  BitWriter writer;
  writer.Write(5, 3);
  writer.Write(0x89ABCDEF, 32);
  writer.Write(1, 1);
  AvatarBitReader reader(writer.data());
  REQUIRE(reader.Read(3) == 5);
  REQUIRE(reader.Read(32) == 0x89ABCDEF);
  REQUIRE(reader.Read(0) == 0);
  reader.Align();
  REQUIRE(reader.rest().empty());
  REQUIRE_FALSE(reader.overrun());
  REQUIRE(reader.Read(32) == 0);
  REQUIRE(reader.overrun());
}

TEST_CASE("Avatar lattice", "[avatar]") {
  BitWriter writer;
  writer.WriteLattice(0.5f, {1.0f, 2.0f, 3.0f}, 4);
  const std::array<uint32_t, 3> indices[] = {{2, 0, 0}, {0, 1, 1}, {0, 2, 1}};
  for (const auto& index : indices) {
    for (const uint32_t value : index) {
      writer.Write(value, 4);
    }
  }
  AvatarBitReader reader(writer.data());
  const AvatarLattice lattice = AvatarLattice::Read(reader);
  REQUIRE(lattice.vector_bits() == 12);

  std::array<float, 3> vector = lattice.ReadVector(reader);
  REQUIRE(vector[0] == Approx(3.0f));
  REQUIRE(vector[1] == Approx(2.0f));
  REQUIRE(vector[2] == Approx(3.0f));
  // An odd layer moves by a third of a row.
  vector = lattice.ReadVector(reader);
  REQUIRE(vector[0] == Approx(1.0f));
  REQUIRE(vector[1] == Approx(2.0f + 0.5f * 1.632993f));
  REQUIRE(vector[2] == Approx(3.0f + 0.5f * 1.732051f * 4.0f / 3.0f));
  // An odd row of an even layer moves by half a point.
  vector = lattice.ReadVector(reader);
  REQUIRE(vector[0] == Approx(1.5f));
  REQUIRE(vector[2] == Approx(3.0f + 0.5f * 1.732051f));
}

TEST_CASE("Avatar asset container", "[avatar]") {
  const std::array<uint8_t, 3> colors = {1, 2, 3};
  std::vector<uint8_t> container =
      MakeAsset(X_AVATAR_BODY_TYPE::Female, X_BINARY_ASSET_TYPE::Component,
                X_AVATAR_SLOT::AvatarSlotHat, colors);
  const auto blocks = ParseAvatarContainer(container);
  REQUIRE(blocks.size() == 2);
  REQUIRE(blocks[1].type == AvatarBlockType::kColorTable);
  REQUIRE(std::ranges::equal(blocks[1].data, colors));

  const auto asset = AvatarAsset::Parse(container);
  REQUIRE(asset);
  REQUIRE(asset->metadata.gender == X_AVATAR_BODY_TYPE::Female);
  REQUIRE(asset->metadata.type == X_BINARY_ASSET_TYPE::Component);
  REQUIRE(asset->metadata.asset_type_details == X_AVATAR_SLOT::AvatarSlotHat);
  REQUIRE(asset->metadata.skeleton_version == X_SKELETON_VERSION::Natal);

  SECTION("cut short") {
    container.pop_back();
    REQUIRE(ParseAvatarContainer(container).size() == 1);
  }
  SECTION("not a container") {
    container[0] = 'X';
    REQUIRE(ParseAvatarContainer(container).empty());
    REQUIRE_FALSE(AvatarAsset::Parse(container));
  }
  SECTION("first metadata version") {
    container = MakeContainer();
    std::array<uint8_t, 13> metadata = {};
    metadata[0] = X_AVATAR_BODY_TYPE::Male;
    metadata[1] = X_BINARY_ASSET_TYPE::Animation;
    AppendBlock(container, AvatarBlockType::kMetadataV1, metadata);
    const auto first = AvatarAsset::Parse(container);
    REQUIRE(first);
    REQUIRE(first->metadata.gender == X_AVATAR_BODY_TYPE::Male);
    REQUIRE(first->metadata.type == X_BINARY_ASSET_TYPE::Animation);
    REQUIRE(first->metadata.skeleton_version == X_SKELETON_VERSION::Nxe);
  }
}

TEST_CASE("Avatar asset with bytes after its last chunk", "[avatar]") {
  const std::array<uint8_t, 4> model = {1, 2, 3, 4};
  std::vector<uint8_t> chunks = MakeChunk(model);
  SECTION("none") {}
  SECTION("fewer than a chunk header") {
    chunks.insert(chunks.end(), 11, 0xA5);
  }
  SECTION("more than a chunk header") {
    chunks.insert(chunks.end(), 116, 0xA5);
  }
  std::vector<uint8_t> container =
      MakeAsset(X_AVATAR_BODY_TYPE::Male, X_BINARY_ASSET_TYPE::Component,
                X_AVATAR_SLOT::AvatarSlotHat);
  AppendBlock(container, AvatarBlockType::kModel, chunks);
  const auto asset = AvatarAsset::Parse(container);
  REQUIRE(asset);
  const auto blocks = asset->ReadBlocks(AvatarBlockType::kModel);
  REQUIRE(blocks.size() == 1);
  REQUIRE(std::ranges::equal(blocks[0], model));
}

TEST_CASE("Avatar container alignment and byte order", "[avatar]") {
  std::vector<uint8_t> container(32);
  std::memcpy(container.data(), "STRB", 4);
  container[4] = 1;
  container[22] = 2;
  container[23] = 2;
  container[26] = 8;
  // Block headers and data are padded to 8 bytes.
  const uint8_t blocks[] = {0, 7, 0, 3, 0, 0, 0, 0, 1, 2, 3, 0, 0, 0, 0, 0,
                            0, 5, 0, 1, 0, 0, 0, 0, 4, 0, 0, 0, 0, 0, 0, 0};
  container.insert(container.end(), std::begin(blocks), std::end(blocks));
  const auto parsed = ParseAvatarContainer(container);
  REQUIRE(parsed.size() == 2);
  REQUIRE(parsed[0].type == AvatarBlockType(7));
  REQUIRE(parsed[0].data.size() == 3);
  REQUIRE(parsed[1].type == AvatarBlockType(5));
  REQUIRE(parsed[1].data.size() == 1);
  REQUIRE(parsed[1].data[0] == 4);
}

TEST_CASE("Avatar pack", "[avatar]") {
  constexpr size_t kHeaderSize = 0x30;
  constexpr size_t kRecordSize = 0x10C;
  constexpr uint32_t kCount = 3;
  const std::array<uint8_t, 1> own = {1};
  const std::array<uint8_t, 1> linked = {2};
  const std::vector<uint8_t> containers[kCount] = {
      MakeAsset(X_AVATAR_BODY_TYPE::All, X_BINARY_ASSET_TYPE::Component,
                X_AVATAR_SLOT::AvatarSlotHair, own),
      {},
      MakeAsset(X_AVATAR_BODY_TYPE::All, X_BINARY_ASSET_TYPE::Component,
                X_AVATAR_SLOT::AvatarSlotHair, linked)};

  std::vector<uint8_t> toc(kHeaderSize + kCount * kRecordSize);
  xe::store_and_swap<uint32_t>(&toc[0], 0x580A07D6);
  xe::store_and_swap<uint32_t>(&toc[0x10], 0x01234567);
  xe::store_and_swap<uint32_t>(&toc[0x14], 0x89ABCDEF);
  xe::store_and_swap<uint32_t>(&toc[0x1C], kCount);
  for (uint32_t i = 0; i < kCount; ++i) {
    uint8_t* record = &toc[kHeaderSize + i * kRecordSize];
    xe::store_and_swap<uint32_t>(record, X_AVATAR_SLOT::AvatarSlotHair);
    record[4] = X_AVATAR_BODY_TYPE::All;
    xe::store_and_swap<uint32_t>(record + kRecordSize - 8,
                                 uint32_t(toc.size()));
    xe::store_and_swap<uint32_t>(record + kRecordSize - 4,
                                 uint32_t(containers[i].size()));
    toc.insert(toc.end(), containers[i].begin(), containers[i].end());
  }
  uint8_t* first = &toc[kHeaderSize];
  first[6] = 1;
  // Two color sets, the second of which starts with this color.
  first[7] = 2 << 4;
  first[5] = X_AVATAR_BODY_TYPE::Female;
  first[8 + 9] = 0x12;
  first[8 + 10] = 0x34;
  first[8 + 11] = 0x56;
  xe::store_and_swap<uint32_t>(first + 0x9C, X_AVATAR_SLOT::AvatarSlotHair);
  xe::store_and_swap<uint32_t>(first + 0xA0, 2 << 16);
  // The second skeleton, a hidden asset, then an unlisted one.
  xe::store_and_swap<uint32_t>(&toc[0x20], 2);
  first[6 + kRecordSize] = 3;
  first[6 + 2 * kRecordSize] = 0;
  xe::store_and_swap<uint32_t>(
      first + 2 * kRecordSize,
      X_AVATAR_SLOT::AvatarSlotHair | X_AVATAR_SLOT::AvatarSlotHat);
  // English and Norwegian names, the first without a terminator in the space a
  // title has for it.
  const auto add_name = [&](XLanguage language, std::u16string_view name) {
    xe::store_and_swap<uint32_t>(
        &toc[kHeaderSize + 0xBC + size_t(language) * 4], uint32_t(toc.size()));
    for (const char16_t character : name) {
      toc.push_back(uint8_t(character >> 8));
      toc.push_back(uint8_t(character));
    }
    toc.insert(toc.end(), 2, 0);
  };
  const std::u16string english(100, u'a');
  add_name(XLanguage::kEnglish, english);
  add_name(XLanguage::kNorwegian, u"\u00E5b");
  first = &toc[kHeaderSize];

  REQUIRE_FALSE(AvatarPack::Load({}));
  REQUIRE_FALSE(AvatarPack::Load(std::vector<uint8_t>(kHeaderSize)));
  std::vector<uint8_t> without_head = toc;
  xe::store_and_swap<uint32_t>(&without_head[0x1C], kCount - 1);
  REQUIRE_FALSE(AvatarPack::Load(without_head));
  const auto pack = AvatarPack::Load(toc);
  REQUIRE(pack);
  REQUIRE(pack->assets().size() == kCount);

  X_AVATAR_ASSET_ID id = pack->GetId(0);
  REQUIRE(id.origin[0] == 0xC1234567);
  REQUIRE(id.origin[1] == 0x89ABCDEF);
  const AvatarAsset* asset = pack->Find(id);
  REQUIRE(asset == &pack->assets()[0]);
  REQUIRE(asset->listed);
  REQUIRE(asset->color_sets.size() == 2);
  REQUIRE(asset->color_sets[1][0] == 0xFF123456);
  const auto blocks = asset->ReadBlocks(AvatarBlockType::kColorTable);
  REQUIRE(blocks.size() == 2);
  REQUIRE(blocks[0][0] == 1);
  REQUIRE(blocks[1][0] == 2);

  SECTION("random avatar") {
    const auto make = [&](uint64_t seed, X_AVATAR_BODY_TYPE body_type) {
      return MakeRandomAvatar(*pack, seed, body_type);
    };
    const X_AVATAR_METADATA avatar = make(5, X_AVATAR_BODY_TYPE::Female);
    const X_AVATAR_METADATA same = make(5, X_AVATAR_BODY_TYPE::Female);
    const X_AVATAR_METADATA other = make(6, X_AVATAR_BODY_TYPE::Female);
    REQUIRE_FALSE(std::memcmp(&avatar, &same, sizeof(avatar)));
    REQUIRE(std::memcmp(&avatar, &other, sizeof(avatar)));
    REQUIRE(avatar.body.id.index == 1);
    REQUIRE(avatar.head.id.index == 2);
    REQUIRE(make(5, X_AVATAR_BODY_TYPE::Male).body.id.index == 0);
  }
  SECTION("listed") {
    using Filter = AvatarAssetFilter;
    constexpr uint32_t kHair = X_AVATAR_SLOT::AvatarSlotHair;
    constexpr uint32_t kHat = X_AVATAR_SLOT::AvatarSlotHat;
    const auto indices = [&](uint32_t slots, uint8_t gender, uint32_t flags) {
      std::vector<uint32_t> result;
      for (const auto& info :
           pack->List({slots, gender, flags}, XLanguage::kEnglish)) {
        result.push_back(info.id.index);
      }
      return result;
    };
    using Indices = std::vector<uint32_t>;
    constexpr uint8_t kMale = X_AVATAR_BODY_TYPE::Male;
    constexpr uint8_t kAll = X_AVATAR_BODY_TYPE::All;
    REQUIRE(indices(kHair | kHat, kMale, 0) == Indices{0});
    REQUIRE(indices(kHair, kMale, Filter::kUnlisted) == Indices{0, 2});
    REQUIRE(indices(kHat, kMale, Filter::kUnlisted) == Indices{2});
    REQUIRE(indices(kHair, kMale, Filter::kUnlisted | Filter::kSameSlots) ==
            Indices{0});
    REQUIRE(indices(kHair, kMale, Filter::kSameGender).empty());
    REQUIRE(indices(kHair, kAll, Filter::kSameGender) == Indices{0});
    REQUIRE(indices(kHair, kMale, Filter::kByStyle).empty());

    const auto list =
        pack->List({kHair, kMale, Filter::kWithNames}, XLanguage::kNorwegian);
    REQUIRE(list.size() == 1);
    const X_AVATAR_ASSET_INFO& info = list[0];
    REQUIRE(!std::memcmp(&info.id, &id, sizeof(id)));
    REQUIRE(info.slots == kHair);
    REQUIRE(info.gender == kAll);
    REQUIRE(info.style == X_AVATAR_BODY_TYPE::Female);
    REQUIRE(info.flags == 1);
    REQUIRE(info.colors[0] == 2 << 4);
    REQUIRE(info.colors[10] == 0x12);
    REQUIRE(info.linked.index == 2);
    REQUIRE(info.container_size == containers[0].size());
    REQUIRE(info.skeleton_versions == 2);
    REQUIRE(info.name[0] == u'\u00E5');
    REQUIRE(info.name[1] == u'b');
    REQUIRE(info.name[2] == 0);

    // Without a Dutch name.
    const X_AVATAR_ASSET_INFO dutch =
        pack->List({kHair, kMale, Filter::kWithNames}, XLanguage::kDutch)[0];
    REQUIRE(dutch.name[62] == u'a');
    REQUIRE(dutch.name[63] == 0);
    REQUIRE(pack->List({kHair, kMale, 0}, XLanguage::kEnglish)[0].name[0] == 0);
  }
  SECTION("not in the pack") {
    id.index = 1;
    REQUIRE_FALSE(pack->Find(id));
    id.index = kCount;
    REQUIRE_FALSE(pack->Find(id));
  }
  SECTION("other slots") {
    id.slots = X_AVATAR_SLOT::AvatarSlotHat;
    REQUIRE_FALSE(pack->Find(id));
  }
  SECTION("another pack") {
    id.origin[1] = 0;
    REQUIRE_FALSE(pack->Find(id));
  }
  SECTION("cut short") {
    toc.resize(kHeaderSize + kRecordSize);
    REQUIRE_FALSE(AvatarPack::Load(toc));
  }
}

TEST_CASE("Avatar skeleton", "[avatar]") {
  BitWriter writer;
  writer.Write(4, 32);
  writer.WriteLattice(0.5f, {0.0f, 0.0f, 0.0f}, 5);
  writer.WriteLattice(1.0f, {0.0f, 0.0f, 0.0f}, 2);
  const std::array<uint32_t, 2> bones[] = {{0xFF, 1}, {0, 3}, {0, 4}, {2, 9}};
  for (const auto& [parent, x] : bones) {
    writer.Write(parent, 8);
    writer.Write(x, 5);
    writer.Write(0, 10);
    writer.Write(0, 6);
  }
  const std::vector<AvatarBone> skeleton = ReadAvatarSkeleton(writer.data());
  REQUIRE(skeleton.size() == 4);
  constexpr uint8_t kNone = AvatarBone::kNone;
  REQUIRE(skeleton[0].parent == kNone);
  REQUIRE(skeleton[0].first_child == 2);
  REQUIRE(skeleton[0].next_sibling == kNone);
  REQUIRE(skeleton[0].local_position[0] == Approx(1.0f));
  REQUIRE(skeleton[1].parent == 0);
  REQUIRE(skeleton[1].first_child == kNone);
  REQUIRE(skeleton[1].next_sibling == kNone);
  REQUIRE(skeleton[2].first_child == 3);
  REQUIRE(skeleton[2].next_sibling == 1);
  REQUIRE(skeleton[3].position[0] == Approx(9.0f));
  REQUIRE(skeleton[3].local_position[0] == Approx(5.0f));

  const std::span<const uint8_t> data = writer.data();
  REQUIRE(ReadAvatarSkeleton(data.first(data.size() - 1)).empty());
}

TEST_CASE("Rotated avatar bones", "[avatar]") {
  const std::vector<AvatarBone> skeleton =
      ReadAvatarSkeleton(MakeRotatedSkeleton());
  REQUIRE(skeleton.size() == 2);
  const float half = std::sqrt(0.5f);
  REQUIRE(skeleton[0].rotation[0] == Approx(half));
  REQUIRE(skeleton[0].rotation[3] == Approx(half));
  REQUIRE(skeleton[0].local_rotation == skeleton[0].rotation);
  REQUIRE(skeleton[1].rotation == std::array<float, 4>{0, 0, 0, 1});
  REQUIRE(skeleton[1].local_rotation[0] == Approx(-half));
  REQUIRE(skeleton[1].local_rotation[3] == Approx(half));
  REQUIRE(skeleton[1].position[2] == Approx(2.0f));
  // The parent's y axis is along z.
  REQUIRE(skeleton[1].local_position[1] == Approx(2.0f));
  REQUIRE(skeleton[1].local_position[2] == Approx(0.0f).margin(1e-6));
}

TEST_CASE("Item an avatar holds", "[avatar]") {
  constexpr uint32_t kResult = 0x40000000;
  constexpr uint32_t kSlot = X_AVATAR_SLOT::AvatarSlotCarryable;
  AvatarPacks packs;
  packs.main = std::make_unique<AvatarPack>();
  packs.legacy = std::make_unique<AvatarPack>();
  AvatarAssetsRequest request = {};
  request.slots = kSlot;
  request.skeleton_version = X_SKELETON_VERSION::Natal;
  request.flip_z = GENERATE(false, true);
  request.result_ptr = kResult;
  request.gpu_ptr = 0xA0000000;
  request.manifest.height = 1.0f;

  std::vector<uint8_t> container =
      MakeAsset(X_AVATAR_BODY_TYPE::All, X_BINARY_ASSET_TYPE::Component, kSlot);
  const auto build = [&] {
    const auto assets = BuildAvatarAssets(
        packs, request, [&](const X_AVATAR_ASSET_ID&) { return container; });
    REQUIRE(assets);
    REQUIRE(assets->result.size() <= GetAvatarAssetsSize(request.slots).result);
    return assets->result;
  };
  // Null when the avatar holds nothing.
  const auto get_item =
      [](std::span<const uint8_t> result) -> const X_AVATAR_CARRYABLE* {
    const auto* assets =
        reinterpret_cast<const X_AVATAR_ASSETS*>(result.data());
    REQUIRE(assets->model_count == 0);
    return assets->carryable_ptr ? reinterpret_cast<const X_AVATAR_CARRYABLE*>(
                                       &result[assets->carryable_ptr - kResult])
                                 : nullptr;
  };

  SECTION("empty hands") { REQUIRE(get_item(build()) == nullptr); }
  SECTION("held") {
    request.manifest.worn[0] = MakeComponent(kSlot, 1);
    request.manifest.worn[0].id.source = X_AVATAR_ASSET_ID::kSourceAward;
    // No draws or textures and an odd count of seams.
    BitWriter model;
    for (uint32_t i = 0; i < 12; ++i) {
      model.Write(0, 32);
    }
    model.Write(1, 32);
    model.Write(0, 32);
    model.Write(0, 32);
    AppendBlock(container, AvatarBlockType::kModel, MakeChunk(model.data()));

    SECTION("without a skeleton") { REQUIRE(get_item(build()) == nullptr); }
    SECTION("with one") {
      AppendBlock(container, AvatarBlockType::kSkeleton,
                  MakeChunk(MakeRotatedSkeleton()));
      const std::vector<uint8_t> result = build();
      const X_AVATAR_CARRYABLE* item = get_item(result);
      REQUIRE(item);
      REQUIRE(item->component.id.index == 1);
      REQUIRE(item->animation_ptr == 0);
      const auto* skeleton = reinterpret_cast<const X_AVATAR_SKELETON*>(
          &result[item->skeleton_ptr - kResult]);
      REQUIRE(skeleton->bone_count == 2);
      const auto* bones = reinterpret_cast<const X_AVATAR_BONE*>(
          &result[skeleton->bones_ptr - kResult]);
      // The root is scaled like the avatar's.
      const float scale =
          reinterpret_cast<const X_AVATAR_ASSETS*>(result.data())
              ->skeleton.bones[0]
              .scale[0];
      REQUIRE(scale > 1.0f);
      REQUIRE(bones[0].scale[0] == scale);
      REQUIRE(bones[0].position[0] == Approx(1.0f));
      REQUIRE(bones[0].local_position[0] == Approx(scale));
      REQUIRE(bones[1].scale[0] == 1.0f);
      const float sign = request.flip_z ? -1.0f : 1.0f;
      REQUIRE(bones[1].position[2] == Approx(2.0f * sign));
      REQUIRE(bones[0].rotation[0] == Approx(std::sqrt(0.5f) * sign));
      REQUIRE(bones[0].rotation[3] == Approx(std::sqrt(0.5f)));
      REQUIRE(bones[1].local_position[1] == Approx(2.0f));
    }
    SECTION("made for the other skeleton") {
      AppendBlock(container, AvatarBlockType::kSkeleton,
                  MakeChunk(MakeRotatedSkeleton()));
      request.skeleton_version = X_SKELETON_VERSION::Nxe;
      REQUIRE(get_item(build()) == nullptr);
    }
    SECTION("made for the first skeleton") {
      AppendBlock(container, AvatarBlockType::kSkeleton,
                  MakeChunk(MakeRotatedSkeleton()));
      // The first block has the metadata.
      constexpr size_t kMetadata = 26 + 9;
      const X_SKELETON_VERSION version = X_SKELETON_VERSION::Nxe;
      std::memcpy(
          &container[kMetadata + offsetof(X_ASSET_METADATA, skeleton_version)],
          &version, sizeof(version));
      const auto asset = AvatarAsset::Parse(container);
      REQUIRE(asset);
      REQUIRE(asset->metadata.skeleton_version == X_SKELETON_VERSION::Nxe);
      REQUIRE(get_item(build()));
    }
    SECTION("not asked for") {
      AppendBlock(container, AvatarBlockType::kSkeleton,
                  MakeChunk(MakeRotatedSkeleton()));
      request.slots = X_AVATAR_SLOT::AvatarSlotHat;
      REQUIRE(get_item(build()) == nullptr);
    }
    SECTION("also worn") {
      AppendBlock(container, AvatarBlockType::kSkeleton,
                  MakeChunk(MakeRotatedSkeleton()));
      request.slots = X_AVATAR_SLOT::AvatarSlotHat;
      request.manifest.worn[0].id.slots = kSlot | request.slots;
      const std::vector<uint8_t> result = build();
      const auto* assets =
          reinterpret_cast<const X_AVATAR_ASSETS*>(result.data());
      REQUIRE(assets->carryable_ptr == 0);
      REQUIRE(assets->model_count == 1);
    }
  }
  SECTION("without a model") {
    request.manifest.worn[0] = MakeComponent(kSlot, 1);
    request.manifest.worn[0].id.source = X_AVATAR_ASSET_ID::kSourceAward;
    AppendBlock(container, AvatarBlockType::kSkeleton,
                MakeChunk(MakeRotatedSkeleton()));
    REQUIRE(get_item(build()) == nullptr);
  }
}

TEST_CASE("Avatar vertices follow the skeleton version", "[avatar]") {
  const auto& from = GetAvatarSkeleton(X_SKELETON_VERSION::Natal);
  const auto& to = GetAvatarSkeleton(X_SKELETON_VERSION::Nxe);
  REQUIRE(from.size() == to.size());
  for (size_t i = 0; i < from.size(); ++i) {
    X_AVATAR_VERTEX vertex = {};
    std::ranges::copy(from[i].position, vertex.position);
    vertex.bone_weights[1] = 255;
    vertex.bones[1] = uint8_t(i);
    ConvertAvatarVertexToNxe(&vertex);
    for (size_t axis = 0; axis < 3; ++axis) {
      REQUIRE(vertex.position[axis] ==
              Approx(to[i].position[axis]).margin(0.0005));
    }
    ConvertAvatarVertexToNatal(&vertex);
    for (size_t axis = 0; axis < 3; ++axis) {
      REQUIRE(vertex.position[axis] ==
              Approx(from[i].position[axis]).margin(0.0001));
    }
  }

  // Between bones that change by different amounts.
  X_AVATAR_VERTEX vertex = {};
  const std::array<float, 3> position = {0.3f, 1.1f, -0.05f};
  std::ranges::copy(position, vertex.position);
  std::ranges::copy(std::array<uint8_t, 4>{102, 77, 51, 25},
                    vertex.bone_weights);
  std::ranges::copy(std::array<uint8_t, 4>{11, 20, 25, 31}, vertex.bones);
  ConvertAvatarVertexToNxe(&vertex);
  REQUIRE(std::abs(vertex.position[0] - position[0]) > 0.005f);
  ConvertAvatarVertexToNatal(&vertex);
  for (size_t axis = 0; axis < 3; ++axis) {
    REQUIRE(vertex.position[axis] == Approx(position[axis]).margin(0.0001));
  }

  // One that follows no bone stays.
  vertex = {};
  std::ranges::copy(position, vertex.position);
  ConvertAvatarVertexToNatal(&vertex);
  for (size_t axis = 0; axis < 3; ++axis) {
    REQUIRE(vertex.position[axis] == position[axis]);
  }
}

TEST_CASE("Clothes made for the first avatar skeleton", "[avatar]") {
  // A shirt with a single vertex, on the left hand of the first skeleton.
  constexpr uint8_t kBone = 33;
  const auto& nxe = GetAvatarSkeleton(X_SKELETON_VERSION::Nxe);
  const auto& natal = GetAvatarSkeleton(X_SKELETON_VERSION::Natal);
  const std::vector<uint8_t> model = MakeModel(kBone, nxe[kBone].position);

  X_ASSET_METADATA metadata = {};
  metadata.gender = X_AVATAR_BODY_TYPE::All;
  metadata.type = X_BINARY_ASSET_TYPE::Component;
  metadata.asset_type_details = X_AVATAR_SLOT::AvatarSlotShirt;
  std::vector<uint8_t> container = MakeContainer();
  // Without the version numbers at both ends.
  AppendBlock(
      container, AvatarBlockType::kMetadataV1,
      {reinterpret_cast<const uint8_t*>(&metadata) + 1, sizeof(metadata) - 2});
  AppendBlock(container, AvatarBlockType::kModel, MakeChunk(model));

  AvatarPacks packs;
  packs.main = std::make_unique<AvatarPack>();
  packs.legacy = std::make_unique<AvatarPack>();
  AvatarAssetsRequest request = {};
  request.slots = X_AVATAR_SLOT::AvatarSlotShirt;
  request.skeleton_version =
      GENERATE(X_SKELETON_VERSION::Nxe, X_SKELETON_VERSION::Natal);
  request.manifest.worn[0] = MakeComponent(request.slots, 1);
  request.manifest.worn[0].id.source = X_AVATAR_ASSET_ID::kSourceAward;
  const auto assets = BuildAvatarAssets(
      packs, request, [&](const X_AVATAR_ASSET_ID&) { return container; });
  REQUIRE(assets);
  REQUIRE(reinterpret_cast<const X_AVATAR_ASSETS*>(assets->result.data())
              ->model_count == 1);
  const auto* vertex =
      reinterpret_cast<const X_AVATAR_VERTEX*>(assets->gpu.data());
  REQUIRE(vertex->bones[0] == kBone);
  const auto& bones =
      request.skeleton_version == X_SKELETON_VERSION::Nxe ? nxe : natal;
  for (size_t axis = 0; axis < 3; ++axis) {
    REQUIRE(vertex->position[axis] ==
            Approx(bones[kBone].position[axis]).margin(0.0005));
  }
}

TEST_CASE("Colors of an avatar's hair and clothes", "[avatar]") {
  constexpr uint32_t kHair = X_AVATAR_SLOT::AvatarSlotHair;
  constexpr uint32_t kHat = X_AVATAR_SLOT::AvatarSlotHat;
  constexpr uint32_t kHairColor = 1;
  // The first is that of the avatar, the others are the part's own.
  constexpr std::array<uint32_t, 4> kParameters = {0xD + kHairColor, 0x16, 0x17,
                                                   0x18};
  const std::array<uint32_t, 3> own = {0xFFFF0000, 0xFF00FF00, 0xFF0000FF};

  AvatarPacks packs;
  packs.main = std::make_unique<AvatarPack>();
  packs.legacy = std::make_unique<AvatarPack>();
  AvatarAssetsRequest request = {};
  request.skeleton_version = X_SKELETON_VERSION::Natal;
  request.manifest.colors[kHairColor] = 0xFF333333;

  const auto get_colors = [&](uint32_t slots, bool chosen) {
    BitWriter table;
    table.Write(1, 32);
    for (const uint32_t color : own) {
      // Another set than the chosen one.
      table.Write(chosen ? 0xFFFFFFFF : color, 32);
      table.Write(0, 32);
    }
    std::vector<uint8_t> container =
        MakeAsset(X_AVATAR_BODY_TYPE::All, X_BINARY_ASSET_TYPE::Component,
                  slots, table.data());
    AppendBlock(container, AvatarBlockType::kModel,
                MakeChunk(MakeModel(0, {}, kParameters)));
    request.slots = slots;
    X_AVATAR_COMPONENT& worn = request.manifest.worn[0];
    worn = MakeComponent(slots, 1);
    worn.id.source = X_AVATAR_ASSET_ID::kSourceAward;
    if (chosen) {
      std::ranges::copy(own, worn.colors);
    }
    const auto assets = BuildAvatarAssets(
        packs, request, [&](const X_AVATAR_ASSET_ID&) { return container; });
    REQUIRE(assets);
    const auto* result =
        reinterpret_cast<const X_AVATAR_ASSETS*>(assets->result.data());
    REQUIRE(result->model_count == 1);
    const auto* draw = reinterpret_cast<const X_AVATAR_DRAW*>(
        &assets->result[result->models[0].draws_ptr - request.result_ptr]);
    std::array<uint32_t, kParameters.size()> colors = {};
    for (size_t i = 0; i < colors.size(); ++i) {
      REQUIRE(draw->parameters[i].id == kParameters[i]);
      for (size_t j = 0; j < 3; ++j) {
        colors[i] = colors[i] << 8 |
                    uint32_t(draw->parameters[i].color[j] * 255.0f + 0.5f);
      }
    }
    return colors;
  };

  using Colors = std::array<uint32_t, kParameters.size()>;
  const Colors kOwn = {0x333333, 0xFF0000, 0x00FF00, 0x0000FF};
  const bool chosen = GENERATE(false, true);
  REQUIRE(get_colors(kHair, chosen) ==
          Colors{0x333333, 0x333333, 0x333333, 0x333333});
  REQUIRE(get_colors(kHat, chosen) == kOwn);
  // A costume or a hood that covers the hair isn't hair.
  REQUIRE(get_colors(kHair | kHat, chosen) == kOwn);
}

TEST_CASE("Avatar items change what is under them", "[avatar]") {
  using enum X_AVATAR_SLOT;
  constexpr uint16_t kUnder = 1;
  constexpr uint16_t kFace = 2;
  constexpr uint16_t kItem = 3;
  constexpr float kFaceHeight = 2.0f;
  constexpr float kItemHeight = 3.0f;
  const uint32_t under = GENERATE(uint32_t(AvatarSlotHead), AvatarSlotBody);
  const bool is_head = under == AvatarSlotHead;

  AvatarPacks packs;
  packs.main = std::make_unique<AvatarPack>();
  packs.legacy = std::make_unique<AvatarPack>();
  AvatarAssetsRequest request = {};
  request.skeleton_version = X_SKELETON_VERSION::Natal;
  request.slots = under | AvatarSlotHat;
  const auto make_component = [](uint32_t slots, uint16_t index) {
    X_AVATAR_COMPONENT component = MakeComponent(slots, index);
    component.id.source = X_AVATAR_ASSET_ID::kSourceAward;
    return component;
  };
  (is_head ? request.manifest.head : request.manifest.body) =
      make_component(under, kUnder);

  // The height of the head or the body, the first model.
  const auto get_height = [&](uint16_t target) {
    const auto read_asset = [&](const X_AVATAR_ASSET_ID& id) {
      std::vector<uint8_t> container = MakeAsset(
          X_AVATAR_BODY_TYPE::All, X_BINARY_ASSET_TYPE::Component, id.slots);
      AppendBlock(container, AvatarBlockType::kModel,
                  MakeChunk(MakeModel(0, {})));
      if (id.index != kUnder) {
        const bool is_item = id.index == kItem;
        AppendBlock(container, AvatarBlockType::kShapeOverrides,
                    MakeShapeOverrides(under, is_item ? target : kUnder,
                                       is_item ? kItemHeight : kFaceHeight));
      }
      return container;
    };
    const auto assets = BuildAvatarAssets(packs, request, read_asset);
    REQUIRE(assets);
    REQUIRE(reinterpret_cast<const X_AVATAR_ASSETS*>(assets->result.data())
                ->components[0]
                .id.index == kUnder);
    return float(reinterpret_cast<const X_AVATAR_VERTEX*>(assets->gpu.data())
                     ->position[1]);
  };

  REQUIRE(get_height(kUnder) == 0.0f);
  if (is_head) {
    request.manifest.face_shapes[0] = make_component(AvatarSlotHead, kFace).id;
    REQUIRE(get_height(kUnder) == kFaceHeight);
  }
  const float before = get_height(kUnder);
  request.manifest.worn[0] = make_component(AvatarSlotHat, kItem);
  // The item has the last word over the face.
  REQUIRE(get_height(kUnder) == kItemHeight);
  // Made for another head or body.
  REQUIRE(get_height(kUnder + 7) == before);
}

TEST_CASE("Avatar clothes", "[avatar]") {
  using enum X_AVATAR_SLOT;
  X_AVATAR_METADATA manifest = {};
  REQUIRE(WearAvatarComponent(MakeComponent(AvatarSlotShirt, 1), &manifest));
  REQUIRE(WearAvatarComponent(MakeComponent(AvatarSlotTrousers, 2), &manifest));
  REQUIRE(WearAvatarComponent(MakeComponent(AvatarSlotHat, 3), &manifest));
  REQUIRE(WornIndices(manifest) == std::vector<uint32_t>{1, 2, 3});

  // A costume takes the place of both.
  REQUIRE(WearAvatarComponent(
      MakeComponent(AvatarSlotShirt | AvatarSlotTrousers, 4), &manifest));
  REQUIRE(WornIndices(manifest) == std::vector<uint32_t>{3, 4});

  // The trousers come back once only a shirt covers the avatar.
  REQUIRE(WearAvatarComponent(MakeComponent(AvatarSlotShirt, 5), &manifest));
  REQUIRE(WornIndices(manifest) == std::vector<uint32_t>{3, 5, 2});
}

TEST_CASE("Avatar a profile keeps", "[avatar]") {
  std::vector<uint8_t> setting(sizeof(X_AVATAR_METADATA));
  for (size_t i = 0; i < setting.size(); ++i) {
    setting[i] = uint8_t(i * 7 + 1);
  }
  X_AVATAR_METADATA manifest = {};
  REQUIRE(ReadStoredAvatar(setting, &manifest) == X_E_SUCCESS);
  REQUIRE(std::memcmp(&manifest, setting.data(), sizeof(manifest)) == 0);

  // Anything but the full size is no avatar, and what was there is wiped.
  const std::vector<uint8_t> empty(sizeof(X_AVATAR_METADATA));
  const auto is_wiped = [&](std::span<const uint8_t> stored) {
    std::memset(&manifest, 0xCD, sizeof(manifest));
    return ReadStoredAvatar(stored, &manifest) == kAvatarNotFound &&
           std::memcmp(&manifest, empty.data(), sizeof(manifest)) == 0;
  };
  REQUIRE(is_wiped({}));
  REQUIRE(is_wiped(std::span(setting).first(setting.size() - 1)));
  setting.push_back(0);
  REQUIRE(is_wiped(setting));
}

TEST_CASE("Avatar asset of a title", "[avatar]") {
  const std::vector<uint8_t> container =
      MakeAsset(X_AVATAR_BODY_TYPE::Female, X_BINARY_ASSET_TYPE::Component,
                X_AVATAR_SLOT::AvatarSlotHat);
  const auto asset = AvatarAsset::Parse(container);
  REQUIRE(asset);
  X_AVATAR_METADATA manifest = {};
  manifest.body = MakeComponent(X_AVATAR_SLOT::AvatarSlotBody, 1);
  REQUIRE(GetAvatarBodyType(manifest) == X_AVATAR_BODY_TYPE::Female);
  const uint32_t color = 0xFF112233;
  const auto wear = [&](X_SKELETON_VERSION version) {
    return WearTitleAvatarAsset(*asset, 0x82001000, 0x1234, {&color, 1},
                                version, &manifest);
  };

  SECTION("fits") {
    REQUIRE(wear(X_SKELETON_VERSION::Natal));
    const X_AVATAR_COMPONENT& worn = manifest.worn[0];
    REQUIRE(worn.id.slots == X_AVATAR_SLOT::AvatarSlotHat);
    REQUIRE(worn.slots == X_AVATAR_SLOT::AvatarSlotHat);
    REQUIRE(worn.id.source == X_AVATAR_ASSET_ID::kSourceTitle);
    REQUIRE(worn.id.origin[0] == 0xC0001234);
    REQUIRE(worn.id.origin[1] == 0x82001000);
    REQUIRE(worn.colors[0] == color);
    REQUIRE(worn.colors[1] == 0xFF00FF00);
  }
  SECTION("other skeleton") {
    REQUIRE_FALSE(wear(X_SKELETON_VERSION::Nxe));
    REQUIRE(WornIndices(manifest).empty());
  }
  SECTION("other body") {
    manifest.body.id.index = 0;
    REQUIRE_FALSE(wear(X_SKELETON_VERSION::Natal));
  }
  SECTION("slots that can't be worn") {
    for (const uint32_t slots :
         {uint32_t(0), uint32_t(X_AVATAR_SLOT::AvatarSlotHead),
          uint32_t(X_AVATAR_SLOT::AvatarSlotBody |
                   X_AVATAR_SLOT::AvatarSlotHat)}) {
      const auto other = AvatarAsset::Parse(MakeAsset(
          X_AVATAR_BODY_TYPE::Female, X_BINARY_ASSET_TYPE::Component, slots));
      REQUIRE(other);
      REQUIRE_FALSE(WearTitleAvatarAsset(*other, 0x82001000, 0x1234, {},
                                         X_SKELETON_VERSION::Natal, &manifest));
    }
  }
}

TEST_CASE("Avatar animation", "[avatar]") {
  BitWriter bone_tracks;
  bone_tracks.Write(0, 32);
  bone_tracks.Write(2, 32);
  for (uint32_t track = 0; track < 2; ++track) {
    for (uint32_t i = 0; i < 3; ++i) {
      bone_tracks.WriteLattice(0.5f, {1.0f, 2.0f, 3.0f + float(track)}, i + 1);
    }
  }
  const std::vector<uint8_t> no_tracks(8);
  BitWriter pairs;
  for (const uint32_t value : {0, 2, 10, 11, 20, 21}) {
    pairs.Write(value, 32);
  }
  std::vector<uint8_t> data = bone_tracks.data();
  const uint32_t bone_tracks_end = uint32_t(data.size());
  data.insert(data.end(), no_tracks.begin(), no_tracks.end());
  const uint32_t second_tracks_end = uint32_t(data.size());
  data.insert(data.end(), no_tracks.begin(), no_tracks.end());
  const uint32_t third_tracks_end = uint32_t(data.size());
  data.insert(data.end(), pairs.data().begin(), pairs.data().end());

  BitWriter header;
  header.Write(100, 32);
  header.WriteFloat(20.0f);
  for (const uint32_t count : {2, 0, 0, 2}) {
    header.Write(count, 32);
  }
  header.Write(bone_tracks_end, 32);
  header.Write(third_tracks_end, 32);
  header.Write(second_tracks_end, 32);
  header.Write(uint32_t(data.size()), 32);
  std::vector<uint8_t> block = header.data();
  block.insert(block.end(), data.begin(), data.end());

  const auto animation = std::make_unique<X_AVATAR_ANIMATION>();
  std::vector<uint8_t> buffer(data.size());
  const bool flip_z = GENERATE(false, true);
  REQUIRE(ReadAvatarAnimation(block, flip_z, buffer, animation.get()));
  REQUIRE(buffer == data);
  REQUIRE(animation->frame_count == 100);
  REQUIRE(animation->frames_per_second == 20.0f);
  REQUIRE(animation->data_size == data.size());
  REQUIRE(animation->bone_tracks.count == 2);
  REQUIRE(animation->bone_tracks.frame_bits == 2 * 3 * (1 + 2 + 3));
  const float sign = flip_z ? -1.0f : 1.0f;
  // Stored from the last track to the first.
  const X_AVATAR_LATTICE* track = animation->bone_tracks.tracks[1];
  REQUIRE(track[0].origin[0] == 1.0f);
  REQUIRE(track[0].origin[2] == 3.0f * sign);
  REQUIRE(track[0].step[0] == 1.0f);
  REQUIRE(track[1].origin[0] == 1.0f * sign);
  REQUIRE(track[1].step[0] == 1.0f * sign);
  REQUIRE(track[1].origin[2] == 3.0f);
  REQUIRE(track[2].origin[2] == 3.0f);
  REQUIRE(track[2].bits[0] == 3);
  REQUIRE(animation->bone_tracks.tracks[0][2].origin[2] == 4.0f);
  REQUIRE(animation->pair_count == 2);
  REQUIRE(animation->pair_total == 32);
  REQUIRE(animation->pairs[1][0] == 11);
  REQUIRE(animation->pairs[1][1] == 10);

  buffer.pop_back();
  REQUIRE_FALSE(ReadAvatarAnimation(block, flip_z, buffer, animation.get()));
  block.pop_back();
  buffer.resize(data.size());
  REQUIRE_FALSE(ReadAvatarAnimation(block, flip_z, buffer, animation.get()));
}

// Where the palms are when an animation block's frame is put on a skeleton.
std::array<std::array<float, 3>, 2> GetPalms(std::span<const uint8_t> block,
                                             size_t frame,
                                             X_SKELETON_VERSION version) {
  constexpr size_t kTracks = 71;
  AvatarBitReader reader(block);
  reader.Skip(12 * 32);
  std::array<std::array<AvatarLattice, 3>, kTracks> lattices;
  size_t frame_bits = 0;
  for (size_t i = kTracks; i-- > 0;) {
    for (AvatarLattice& lattice : lattices[i]) {
      lattice = AvatarLattice::Read(reader);
      frame_bits += lattice.vector_bits();
    }
  }
  reader.Skip(3 * (4 * 32 + 3 * 6) + frame * frame_bits);
  // The other way around than above.
  std::array<std::array<float, 3>, kTracks> offsets, rotations;
  for (size_t i = 0; i < kTracks; ++i) {
    offsets[i] = lattices[i][0].ReadVector(reader);
    rotations[i] = lattices[i][1].ReadVector(reader);
    lattices[i][2].ReadVector(reader);
  }
  REQUIRE_FALSE(reader.overrun());

  const auto rotate = [](std::array<float, 3> vector,
                         const std::array<float, 3>& rotation) {
    const float half = std::hypot(rotation[0], rotation[1], rotation[2]);
    if (half == 0.0f) {
      return vector;
    }
    const float x = rotation[0] / half, y = rotation[1] / half,
                z = rotation[2] / half;
    const float sine = std::sin(2 * half), cosine = std::cos(2 * half);
    const float along =
        (x * vector[0] + y * vector[1] + z * vector[2]) * (1 - cosine);
    return std::array<float, 3>{
        vector[0] * cosine + (y * vector[2] - z * vector[1]) * sine + x * along,
        vector[1] * cosine + (z * vector[0] - x * vector[2]) * sine + y * along,
        vector[2] * cosine + (x * vector[1] - y * vector[0]) * sine +
            z * along};
  };
  const auto& bones = GetAvatarSkeleton(version);
  std::array<std::array<float, 3>, 2> palms = {};
  for (size_t side = 0; side < palms.size(); ++side) {
    // Out from the palm to the root.
    for (uint8_t bone = side ? 45 : 38; bone != AvatarBone::kNone;
         bone = bones[bone].parent) {
      palms[side] = rotate(palms[side], rotations[bone]);
      for (size_t axis = 0; axis < 3; ++axis) {
        palms[side][axis] +=
            bones[bone].local_position[axis] + offsets[bone][axis];
      }
    }
  }
  return palms;
}

TEST_CASE("Animation of an item made for the first skeleton", "[avatar]") {
  constexpr uint32_t kTracks = 71;
  constexpr uint32_t kFrames = 20;
  constexpr uint32_t kBits = 12;
  constexpr float kScale = 2e-5f;
  // Arms bent forward, which move, or stretched all the way down.
  const bool is_stretched = GENERATE(false, true);
  std::array<std::array<float, 3>, kTracks> rotations = {};
  rotations[5] = {0.05f, 0.1f, 0.0f};
  rotations[20] = {0.1f, -0.3f, -0.5f};
  rotations[22] = {0.1f, 0.3f, 0.5f};
  rotations[25] = {0.0f, -0.5f, 0.0f};
  rotations[28] = {0.0f, 0.4f, 0.0f};
  rotations[33] = {0.2f, 0.01f, 0.1f};
  rotations[36] = {0.1f, 0.01f, -0.1f};
  if (is_stretched) {
    rotations[5] = {};
    rotations[20] = {0.0f, 0.01f, -0.75f};
    rotations[22] = {0.0f, 0.01f, 0.75f};
    for (const size_t bone : {25, 28, 33, 36}) {
      rotations[bone] = {0.0f, 0.01f, 0.0f};
    }
  }

  BitWriter bone_tracks;
  bone_tracks.Write(0, 32);
  bone_tracks.Write(kTracks, 32);
  for (uint32_t track = kTracks; track-- > 0;) {
    bone_tracks.WriteLattice(kScale, {0.0f, 0.0f, 0.0f}, 0);
    bone_tracks.WriteLattice(kScale, rotations[track],
                             rotations[track][1] != 0.0f ? kBits : 0);
    bone_tracks.WriteLattice(kScale, {0.0f, 0.0f, 0.0f}, 0);
  }
  // Room for a track more.
  for (uint32_t i = 0; i < 3; ++i) {
    bone_tracks.WriteLattice(0.0f, {0.0f, 0.0f, 0.0f}, 0);
  }
  for (uint32_t frame = 0; frame < kFrames; ++frame) {
    for (uint32_t track = 0; track < kTracks; ++track) {
      for (uint32_t axis = 0; rotations[track][1] != 0.0f && axis < 3; ++axis) {
        bone_tracks.Write(
            (frame * (axis + 1) * (track + 7) * 13) % (1 << kBits), kBits);
      }
    }
  }
  const uint32_t end = uint32_t(bone_tracks.data().size());
  BitWriter header;
  header.Write(kFrames, 32);
  header.WriteFloat(15.0f);
  for (const uint32_t value : {kTracks, 0u, 0u, 0u, end, end, end, end}) {
    header.Write(value, 32);
  }
  std::vector<uint8_t> block = header.data();
  block.insert(block.end(), bone_tracks.data().begin(),
               bone_tracks.data().end());
  // What follows stays as it is.
  block.push_back(0xA5);
  std::vector<uint8_t> converted = block;

  SECTION("the hands stay where they were") {
    REQUIRE(ConvertAvatarAnimationToNatal(converted));
    REQUIRE(converted.size() == block.size());
    REQUIRE(converted.back() == 0xA5);
    float left_alone = 0.0f;
    float farthest = 0.0f;
    for (uint32_t frame = 0; frame < kFrames; ++frame) {
      const auto wanted = GetPalms(block, frame, X_SKELETON_VERSION::Nxe);
      const auto palms = GetPalms(converted, frame, X_SKELETON_VERSION::Natal);
      const auto before = GetPalms(block, frame, X_SKELETON_VERSION::Natal);
      for (size_t side = 0; side < palms.size(); ++side) {
        const auto distance = [&](const std::array<float, 3>& palm) {
          return std::hypot(palm[0] - wanted[side][0],
                            palm[1] - wanted[side][1],
                            palm[2] - wanted[side][2]);
        };
        farthest = std::max(farthest, distance(palms[side]));
        left_alone = std::max(left_alone, distance(before[side]));
      }
    }
    // Higher shoulders and a shorter palm keep a stretched arm from getting
    // all the way down.
    REQUIRE(farthest < (is_stretched ? 0.025f : 0.001f));
    // The animation as it came puts the hands elsewhere.
    REQUIRE(left_alone > 0.03f);
  }
  SECTION("damaged") {
    SECTION("cut short") { converted.resize(converted.size() / 2); }
    SECTION("more frames than there are") { converted[1] = 1; }
    SECTION("another skeleton's") { converted[44] = 70; }
    SECTION("empty") { converted.clear(); }
    const std::vector<uint8_t> before = converted;
    REQUIRE_FALSE(ConvertAvatarAnimationToNatal(converted));
    REQUIRE(converted == before);
  }
}

}  // namespace
