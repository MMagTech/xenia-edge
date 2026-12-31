/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/avatar_animation.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <vector>

#include "xenia/kernel/xam/avatar_pack.h"
#include "xenia/kernel/xam/avatar_skeleton.h"

namespace xe {
namespace kernel {
namespace xam {

// The lattices of a track are of the position, the rotation and for bones the
// scale.
template <size_t kMaxTracks, size_t kLatticesPerTrack>
static bool ReadTracks(std::span<const uint8_t> data, bool flip_z,
                       X_AVATAR_TRACKS<kMaxTracks, kLatticesPerTrack>* tracks) {
  AvatarBitReader reader(data);
  tracks->unk0 = reader.Read(32);
  const uint32_t count = reader.Read(32);
  if (count > kMaxTracks) {
    return false;
  }
  tracks->count = count;
  uint32_t frame_bits = 0;
  // The last track comes first.
  for (uint32_t track = count; track-- > 0;) {
    for (size_t i = 0; i < kLatticesPerTrack; ++i) {
      const AvatarLattice lattice = AvatarLattice::Read(reader);
      X_AVATAR_LATTICE& out = tracks->tracks[track][i];
      out.scale = lattice.scale;
      for (size_t axis = 0; axis < 3; ++axis) {
        const bool is_flipped =
            flip_z && ((i == 0 && axis == 2) || (i == 1 && axis != 2));
        const float sign = is_flipped ? -1.0f : 1.0f;
        out.step[axis] = lattice.scale * AvatarLattice::kSteps[axis] * sign;
        out.origin[axis] = lattice.origin[axis] * sign;
        out.bits[axis] = lattice.bits[axis];
      }
      frame_bits += lattice.vector_bits();
    }
  }
  tracks->frame_bits = frame_bits;
  return !reader.overrun();
}

bool ReadAvatarAnimation(std::span<const uint8_t> block, bool flip_z,
                         std::span<uint8_t> buffer,
                         X_AVATAR_ANIMATION* animation) {
  AvatarBitReader reader(block);
  const uint32_t frame_count = reader.Read(32);
  const float frames_per_second = reader.ReadFloat();
  uint32_t track_counts[4];
  for (uint32_t& count : track_counts) {
    count = reader.Read(32);
  }
  const uint32_t bone_tracks_end = reader.Read(32);
  const uint32_t third_tracks_end = reader.Read(32);
  const uint32_t second_tracks_end = reader.Read(32);
  const uint32_t size = reader.Read(32);
  if (reader.overrun() || size > reader.rest().size() || size > buffer.size() ||
      bone_tracks_end > second_tracks_end ||
      second_tracks_end > third_tracks_end || third_tracks_end > size) {
    return false;
  }
  const std::span<const uint8_t> data = reader.rest().first(size);
  if (!ReadTracks(data.first(bone_tracks_end), flip_z,
                  &animation->bone_tracks) ||
      !ReadTracks(data.first(second_tracks_end).subspan(bone_tracks_end),
                  flip_z, &animation->second_tracks) ||
      !ReadTracks(data.first(third_tracks_end).subspan(second_tracks_end),
                  flip_z, &animation->third_tracks)) {
    return false;
  }

  AvatarBitReader pairs(data.subspan(third_tracks_end));
  animation->unk591C = pairs.Read(32);
  const uint32_t pair_count = pairs.Read(32);
  if (pair_count > std::size(animation->pairs)) {
    return false;
  }
  uint32_t pair_total = 0;
  for (uint32_t pair = pair_count; pair-- > 0;) {
    animation->pairs[pair][1] = pairs.Read(32);
    const uint32_t first = pairs.Read(32);
    animation->pairs[pair][0] = first;
    pair_total += first;
  }
  if (pairs.overrun()) {
    return false;
  }
  animation->pair_count = pair_count;
  animation->pair_total = pair_total;

  animation->frame_count = frame_count;
  animation->frames_per_second = frames_per_second;
  std::ranges::copy(track_counts, animation->track_counts);
  animation->bone_tracks_end = bone_tracks_end;
  animation->second_tracks_end = second_tracks_end;
  animation->third_tracks_end = third_tracks_end;
  animation->data_size = size;
  std::ranges::copy(data, buffer.begin());
  return true;
}

// |value| must fit in |width| bits.
static void WriteBits(std::span<uint8_t> data, size_t position, uint32_t value,
                      uint32_t width) {
  for (uint32_t i = 0; i < width; ++i, ++position) {
    const uint8_t mask = uint8_t(1 << (position % 8));
    uint8_t& byte = data[position / 8];
    byte = (value >> i) & 1 ? byte | mask : byte & ~mask;
  }
}

// Makes the lattice fit the vectors without changing its bits.
static void FitLattice(std::span<const std::array<float, 3>> vectors,
                       AvatarLattice* lattice) {
  std::array<float, 3> low = vectors.front();
  std::array<float, 3> high = vectors.front();
  for (const std::array<float, 3>& vector : vectors) {
    for (size_t axis = 0; axis < 3; ++axis) {
      low[axis] = std::min(low[axis], vector[axis]);
      high[axis] = std::max(high[axis], vector[axis]);
    }
  }
  for (size_t axis = 0; axis < 3; ++axis) {
    if (lattice->bits[axis]) {
      // One step is lost to the shift of the odd layers.
      const double steps =
          std::max(std::exp2(double(lattice->bits[axis])) - 2.0, 0.5);
      lattice->scale =
          std::max(lattice->scale, float((high[axis] - low[axis]) / steps /
                                         AvatarLattice::kSteps[axis]));
    }
  }
  constexpr std::array<float, 3> kShifts = {0.5f, 0.0f, 1.0f / 3.0f};
  for (size_t axis = 0; axis < 3; ++axis) {
    const float shift =
        lattice->scale * AvatarLattice::kSteps[axis] * kShifts[axis];
    lattice->origin[axis] = lattice->bits[axis]
                                ? low[axis] - shift
                                : (low[axis] + high[axis] - shift) / 2;
  }
}

static std::array<uint32_t, 3> GetLatticeIndex(
    const AvatarLattice& lattice, const std::array<float, 3>& vector) {
  std::array<uint32_t, 3> index = {};
  const auto find = [&](size_t axis, float shift) {
    const double step = double(lattice.scale) * AvatarLattice::kSteps[axis];
    const double value =
        (double(vector[axis]) - lattice.origin[axis]) / step - shift + 0.5;
    const double last = std::exp2(double(lattice.bits[axis])) - 1.0;
    // Also for what isn't a number.
    index[axis] = value > 0.0 ? uint32_t(std::min(value, last)) : 0;
  };
  // See AvatarLattice::ReadVector().
  find(1, 0.0f);
  find(2, index[1] & 1 ? 1.0f / 3.0f : 0.0f);
  find(0, (index[1] ^ index[2]) & 1 ? 0.5f : 0.0f);
  return index;
}

bool ConvertAvatarAnimationToNatal(std::span<uint8_t> block) {
  constexpr size_t kHeaderBits = 10 * 32;
  // The frames come after room for this many tracks.
  constexpr size_t kMaxTracks = 72;
  constexpr size_t kLatticeBits = 4 * 32 + 3 * 6;
  constexpr size_t kTracksBits = 2 * 32;
  constexpr size_t kFramesBegin = kTracksBits + kMaxTracks * 3 * kLatticeBits;

  AvatarBitReader header(block);
  const uint32_t frame_count = header.Read(32);
  header.Skip(5 * 32);
  const uint32_t bone_tracks_end = header.Read(32);
  if (block.size() < kHeaderBits / 8 ||
      bone_tracks_end > block.size() - kHeaderBits / 8) {
    return false;
  }
  const std::span<uint8_t> data =
      block.subspan(kHeaderBits / 8, bone_tracks_end);

  struct Track {
    // Of the position, the rotation and the scale.
    std::array<AvatarLattice, 3> lattices;
    size_t header_position;
    // In a frame.
    size_t position;
  };
  std::array<Track, kMaxTracks> tracks = {};
  AvatarBitReader reader(data);
  reader.Skip(32);
  const uint32_t count = reader.Read(32);
  if (count != GetAvatarSkeleton(X_SKELETON_VERSION::Nxe).size() ||
      count > kMaxTracks) {
    return false;
  }
  size_t header_position = kTracksBits;
  // The last track comes first here, and the first one in the frames.
  for (uint32_t i = count; i-- > 0;) {
    Track& track = tracks[i];
    track.header_position = header_position;
    for (AvatarLattice& lattice : track.lattices) {
      lattice = AvatarLattice::Read(reader);
    }
    header_position += 3 * kLatticeBits;
  }
  size_t frame_bits = 0;
  for (Track& track : std::span(tracks).first(count)) {
    track.position = frame_bits;
    for (const AvatarLattice& lattice : track.lattices) {
      frame_bits += lattice.vector_bits();
    }
  }
  // Without bits every frame is the same.
  const size_t frames = frame_bits ? frame_count : 1;
  if (!frames || kFramesBegin + frames * frame_bits > data.size() * 8) {
    return false;
  }

  constexpr size_t kArms = kAvatarArmBones.size();
  constexpr size_t kArmBones = kAvatarArmBones[0].size();
  std::array<std::vector<std::array<float, 3>>, kArms * kArmBones> rotations;
  std::array<AvatarBoneKey, kMaxTracks> keys = {};
  for (size_t frame = 0; frame < frames; ++frame) {
    for (uint32_t i = 0; i < count; ++i) {
      AvatarBitReader key(data);
      key.Skip(kFramesBegin + frame * frame_bits + tracks[i].position);
      keys[i].offset = tracks[i].lattices[0].ReadVector(key);
      keys[i].rotation = tracks[i].lattices[1].ReadVector(key);
    }
    ConvertAvatarPoseToNatal(std::span(keys).first(count));
    for (size_t i = 0; i < rotations.size(); ++i) {
      rotations[i].push_back(
          keys[kAvatarArmBones[i / kArmBones][i % kArmBones]].rotation);
    }
  }

  for (size_t i = 0; i < rotations.size(); ++i) {
    Track& track = tracks[kAvatarArmBones[i / kArmBones][i % kArmBones]];
    AvatarLattice& lattice = track.lattices[1];
    FitLattice(rotations[i], &lattice);
    size_t position = track.header_position + kLatticeBits;
    for (const float value : {lattice.scale, lattice.origin[0],
                              lattice.origin[1], lattice.origin[2]}) {
      WriteBits(data, position, std::bit_cast<uint32_t>(value), 32);
      position += 32;
    }
    for (size_t frame = 0; frame < frames; ++frame) {
      const auto index = GetLatticeIndex(lattice, rotations[i][frame]);
      position = kFramesBegin + frame * frame_bits + track.position +
                 track.lattices[0].vector_bits();
      for (size_t axis = 0; axis < 3; ++axis) {
        WriteBits(data, position, index[axis], lattice.bits[axis]);
        position += lattice.bits[axis];
      }
    }
  }
  return true;
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe
