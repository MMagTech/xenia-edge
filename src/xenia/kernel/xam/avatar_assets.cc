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

#include "xenia/kernel/xam/avatar_assets.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <map>
#include <memory>
#include <random>

#include "xenia/base/cvar.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/base/math.h"
#include "xenia/base/memory.h"
#include "xenia/cpu/lzx.h"
#include "xenia/emulator.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/util/shim_utils.h"
#include "xenia/kernel/xam/avatar_award.h"
#include "xenia/kernel/xam/avatar_stored_items.h"
#include "xenia/vfs/virtual_file_system.h"

DEFINE_path(avatar_asset_pack_path, "",
            "The system avatar asset package (FFFE07DF00000002 from a disc's "
            "$SystemUpdate folder, or the AvatarAssetPack on Kinect Sports' "
            "disc), or the AvatarAssetPack.toc from one. Without it, avatars "
            "come from the installed system files (Tools > Install System "
            "Files), else from the running title's disc when it has a "
            "package.",
            "Kernel");

namespace xe {
namespace kernel {
namespace xam {

namespace {

constexpr uint8_t kTocMagic[16] = {0x8A, 0x76, 0x2D, 0xF4, 0xC0, 0x67,
                                   0x4B, 0x66, 0xB4, 0xEE, 0x56, 0x46,
                                   0x6B, 0x1B, 0x82, 0x80};
constexpr size_t kTocHeaderSize = 0x28;
constexpr size_t kTocRecordSize = 0xF8;
// The later layout, in the package of system update 17559: a longer header,
// and 18 names in a record where the other has 13 (after Kixenia,
// github.com/davicarlos/kixenia,
// src/xenia/kernel/xam/xam_avatar_assets.cc).
constexpr uint8_t kLaterTocMagic[16] = {0x58, 0x0A, 0x07, 0xD6, 0x4B, 0xCD,
                                        0x40, 0xBE, 0xBF, 0x37, 0x25, 0x4B,
                                        0xE8, 0x26, 0xFB, 0x0B};
constexpr size_t kLaterTocHeaderSize = 0x30;
constexpr size_t kLaterTocRecordSize = 0x10C;

constexpr uint32_t kStrbBlockAnimation = 1;
constexpr uint32_t kStrbBlockTexture = 2;
constexpr uint32_t kStrbBlockModel = 3;
constexpr uint32_t kStrbBlockShapeOverrides = 4;
constexpr uint32_t kStrbBlockSkeleton = 5;
constexpr uint32_t kStrbBlockColorTable = 7;
constexpr uint32_t kStrbBlockMetadata = 8;

constexpr uint32_t kSlotHead = 0x1;
constexpr uint32_t kSlotBody = 0x2;
constexpr uint32_t kSlotHair = 0x4;
constexpr uint32_t kSlotHat = 0x40;
// Linked to by clothing records: their hiding templates.
constexpr uint32_t kSlotHidingTemplate = 0x1000000;

// A manifest component that's a title's custom asset (XamAvatarSetCustomAsset):
// {slots, 'XCUS', its guest address, its size, slots << 16, 3 colors}.
constexpr uint32_t kCustomAssetMarker = 0x58435553;

// Asset positions are three indices into a hexagonal close-packed lattice,
// as xam's 0x81970FA0 reads them: the steps are the scale times 2,
// sqrt(6) * 2/3 and sqrt(3) (set at 0x81A70E98), odd y layers move a third
// of a z step and odd rows (y and z indices of different parity) half an x
// step (0x8163338C and 0x81633390).
void DequantizeLatticePosition(const uint32_t index[3], float scale,
                               const float origin[3], float out[3]) {
  const float step[3] = {2.0f * scale, 1.63299316f * scale,
                         1.73205081f * scale};
  out[0] = float(index[0]) * step[0] + origin[0];
  out[1] = float(index[1]) * step[1] + origin[1];
  out[2] = float(index[2]) * step[2] + origin[2];
  if (index[1] & 1) {
    out[2] += step[2] * (1.0f / 3.0f);
  }
  if ((index[1] ^ index[2]) & 1) {
    out[0] += step[0] * 0.5f;
  }
}

// Results: a header, the skeleton (at 0x40, its bones at 0x100), then per
// model its asset ID (32 bytes), its entry (52), textures (44 each) and draw
// batches (512 each).
constexpr uint32_t kResultSize = 0x10000;

uint32_t LoadLE32(const uint8_t* p) {
  return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 |
         uint32_t(p[3]) << 24;
}

float LoadLE32Float(const uint8_t* p) {
  const uint32_t bits = LoadLE32(p);
  float value;
  std::memcpy(&value, &bits, sizeof(value));
  return value;
}

void StoreBE32Float(uint8_t* p, float value) {
  uint32_t bits;
  std::memcpy(&bits, &value, sizeof(bits));
  xe::store_and_swap<uint32_t>(p, bits);
}

uint32_t FloatBits(float value) {
  uint32_t bits;
  std::memcpy(&bits, &value, sizeof(bits));
  return bits;
}

// Reads a file stored in consecutive blocks of an STFS package (PIRS, LIVE or
// CON), as the system avatar package is.
bool ReadStfsFile(std::span<const uint8_t> package, std::string_view name,
                  std::vector<uint8_t>* out) {
  if (package.size() < 0x1000) {
    return false;
  }
  const uint32_t magic = xe::load_and_swap<uint32_t>(package.data());
  if (magic != 0x50495253 && magic != 0x4C495645 && magic != 0x434F4E20) {
    return false;
  }
  const uint32_t header_size = xe::load_and_swap<uint32_t>(&package[0x340]);
  // The volume descriptor: block separation, file table block count and
  // first block (little-endian).
  const uint8_t* descriptor = &package[0x379];
  const uint32_t step = (descriptor[2] & 1) ? 1 : 2;
  const uint32_t table_blocks = descriptor[3] | descriptor[4] << 8;
  const uint32_t table_block =
      descriptor[5] | descriptor[6] << 8 | descriptor[7] << 16;
  const size_t base = xe::align<size_t>(header_size, 0x1000);
  auto block_offset = [&](uint32_t block) {
    // Hash tables come before every 0xAA data blocks, and higher level ones
    // before every 0x70E4.
    uint32_t n = block + (block / 0xAA + 1) * step;
    if (block >= 0xAA) {
      n += (block / 0x70E4 + 1) * step;
      if (block >= 0x70E4) {
        n += step;
      }
    }
    return base + size_t(n) * 0x1000;
  };
  for (uint32_t i = 0; i < table_blocks; ++i) {
    const size_t table = block_offset(table_block + i);
    for (uint32_t k = 0; k < 64; ++k) {
      const size_t entry = table + k * 0x40;
      if (entry + 0x40 > package.size()) {
        return false;
      }
      const uint8_t* e = &package[entry];
      const uint32_t name_length = e[0x28] & 0x3F;
      if (!name_length || std::string_view(reinterpret_cast<const char*>(e),
                                           name_length) != name) {
        continue;
      }
      if (!(e[0x28] & 0x40)) {
        XELOGE("Avatars: {} isn't stored in consecutive blocks", name);
        return false;
      }
      const uint32_t start = e[0x2F] | e[0x30] << 8 | e[0x31] << 16;
      const uint32_t size = xe::load_and_swap<uint32_t>(e + 0x34);
      out->resize(size);
      for (uint32_t b = 0; size_t(b) * 0x1000 < size; ++b) {
        const size_t offset = block_offset(start + b);
        const size_t length = std::min<size_t>(0x1000, size - b * 0x1000);
        if (offset + length > package.size()) {
          return false;
        }
        std::memcpy(out->data() + size_t(b) * 0x1000, &package[offset], length);
      }
      return true;
    }
  }
  return false;
}

bool ReadHostFile(const std::filesystem::path& path,
                  std::vector<uint8_t>* out) {
  FILE* file = xe::filesystem::OpenFile(path, "rb");
  if (!file) {
    return false;
  }
  std::fseek(file, 0, SEEK_END);
  const long size = std::ftell(file);
  std::fseek(file, 0, SEEK_SET);
  out->resize(size > 0 ? size_t(size) : 0);
  const bool ok = std::fread(out->data(), 1, out->size(), file) == out->size();
  std::fclose(file);
  return ok && !out->empty();
}

bool ReadGuestFile(std::string_view path, std::vector<uint8_t>* out) {
  vfs::File* file = nullptr;
  vfs::FileAction action;
  if (kernel_state()->file_system()->OpenFile(
          nullptr, path, vfs::FileDisposition::kOpen,
          vfs::FileAccess::kGenericRead, false, true, &file,
          &action) != X_STATUS_SUCCESS) {
    return false;
  }
  out->resize(file->entry()->size());
  size_t read = 0;
  const X_STATUS status = file->ReadSync(std::span<uint8_t>(*out), 0, &read);
  file->Destroy();
  return XSUCCEEDED(status) && read == out->size() && !out->empty();
}

// The TOC itself, or the one in an avatar asset package.
bool ExtractToc(std::vector<uint8_t> data, std::vector<uint8_t>* toc) {
  if (data.size() >= sizeof(kTocMagic) &&
      (!std::memcmp(data.data(), kTocMagic, sizeof(kTocMagic)) ||
       !std::memcmp(data.data(), kLaterTocMagic, sizeof(kLaterTocMagic)))) {
    *toc = std::move(data);
    return true;
  }
  return ReadStfsFile(data, "AvatarAssetPack.toc", toc);
}

struct StrbBlock {
  uint32_t id;
  size_t offset;
  size_t length;
};

// An STRB container's blocks (after Velocity's AvatarAsset): a header with
// the endianness, the sizes of block IDs and lengths and the alignment, then
// blocks of {ID, length, field size} and their data.
bool ParseStrb(std::span<const uint8_t> data, std::vector<StrbBlock>* blocks) {
  if (data.size() < 0x20 || std::memcmp(data.data(), "STRB", 4)) {
    return false;
  }
  const bool alignment_stored = data[4] != 0;
  const bool little_endian = data[5] != 0;
  const uint32_t id_size = data[22];
  const uint32_t span_size = data[23];
  const size_t alignment = alignment_stored ? std::max<size_t>(data[26], 1) : 1;
  if (!id_size || id_size > 4 || !span_size || span_size > 4) {
    return false;
  }
  auto round = [alignment](size_t value) {
    return (value + alignment - 1) / alignment * alignment;
  };
  auto read = [&](size_t offset, uint32_t size) {
    uint32_t value = 0;
    for (uint32_t i = 0; i < size; ++i) {
      const uint32_t byte = data[offset + i];
      value |= little_endian ? byte << (8 * i) : byte << (8 * (size - 1 - i));
    }
    if (size < 4 && (value >> (8 * size - 1)) & 1) {
      value |= ~0u << (8 * size);
    }
    return int32_t(value);
  };
  const size_t header = round(id_size + 2 * span_size);
  size_t cursor = round(alignment_stored ? 30 : 0x1A);
  while (cursor + header <= data.size()) {
    const int32_t id = read(cursor, id_size);
    const int32_t length = read(cursor + id_size, span_size);
    const size_t offset = cursor + header;
    if (id == -1 || length < 0 || offset + size_t(length) > data.size()) {
      break;
    }
    blocks->push_back({uint32_t(id), offset, size_t(length)});
    cursor = offset + round(size_t(length));
  }
  return true;
}

bool DecompressAssetData(std::span<const uint8_t> data,
                         std::vector<uint8_t>* out, size_t max_chunks);

// The data of an STRB container's first block of the type (or a later one, for
// skip over 0), decompressed for models and textures.
bool ReadStrbBlock(std::span<const uint8_t> strb, uint32_t block_id,
                   std::vector<uint8_t>* out, uint32_t skip = 0) {
  std::vector<StrbBlock> blocks;
  if (!ParseStrb(strb, &blocks)) {
    return false;
  }
  for (const StrbBlock& block : blocks) {
    if (block.id != block_id) {
      continue;
    }
    if (skip) {
      --skip;
      continue;
    }
    const std::span<const uint8_t> data =
        strb.subspan(block.offset, block.length);
    if (block_id == kStrbBlockModel || block_id == kStrbBlockTexture) {
      return DecompressAssetData(data, out, SIZE_MAX);
    }
    out->assign(data.begin(), data.end());
    return true;
  }
  return false;
}

// Model and texture block data: chunks of {u32 compressed size, u32 output
// offset, u32 output size} (little-endian), each an LZX stream of its own
// with a 32 KB window.
bool DecompressAssetData(std::span<const uint8_t> data,
                         std::vector<uint8_t>* out, size_t max_chunks) {
  out->clear();
  size_t cursor = 0;
  for (size_t chunk = 0; chunk < max_chunks && cursor + 12 <= data.size();
       ++chunk) {
    const uint32_t compressed_size = LoadLE32(&data[cursor]);
    const uint32_t output_offset = LoadLE32(&data[cursor + 4]);
    const uint32_t output_size = LoadLE32(&data[cursor + 8]);
    if (cursor + 12 + compressed_size > data.size() || !output_size ||
        output_size > 0x10000 || output_offset > (32u << 20)) {
      return false;
    }
    if (out->size() < size_t(output_offset) + output_size) {
      out->resize(size_t(output_offset) + output_size);
    }
    if (lzx_decompress(&data[cursor + 12], compressed_size,
                       out->data() + output_offset, output_size, 0x8000,
                       nullptr, 0)) {
      return false;
    }
    cursor += 12 + compressed_size;
  }
  return !out->empty();
}

// Fields of a bit stream, least significant bit first.
class BitReader {
 public:
  explicit BitReader(std::span<const uint8_t> data) : data_(data) {}
  uint32_t Read(size_t bit, uint32_t width) const {
    if (!width) {
      return 0;
    }
    const size_t byte = bit >> 3;
    uint64_t value = 0;
    for (size_t i = 0; i < 8 && byte + i < data_.size(); ++i) {
      value |= uint64_t(data_[byte + i]) << (8 * i);
    }
    value >>= bit & 7;
    return uint32_t(value & ((uint64_t(1) << width) - 1));
  }
  size_t size_bits() const { return data_.size() * 8; }

 private:
  std::span<const uint8_t> data_;
};

// texture_util's GetTiledOffset2D: a block's offset in a tiled texture.
int32_t TiledOffset2D(int32_t x, int32_t y, uint32_t pitch,
                      uint32_t bytes_per_block_log2) {
  pitch = xe::align<uint32_t>(pitch, 32);
  const int32_t macro = ((x >> 5) + (y >> 5) * int32_t(pitch >> 5))
                        << (bytes_per_block_log2 + 7);
  const int32_t micro = ((x & 7) + ((y & 0xE) << 2)) << bytes_per_block_log2;
  const int32_t offset =
      macro + ((micro & ~0xF) << 1) + (micro & 0xF) + ((y & 1) << 4);
  return ((offset & ~0x1FF) << 3) + ((y & 16) << 7) + ((offset & 0x1C0) << 2) +
         (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) + (offset & 0x3F);
}

// A DXT texture format's block size (D3DFORMAT: the GPU format in the low 6
// bits, tiled with bit 8), 0 for anything else.
uint32_t TextureBlockBytes(uint32_t format) {
  switch (format & 0x3F) {
    case 0x12:  // DXT1
      return 8;
    case 0x13:  // DXT2/3
    case 0x14:  // DXT4/5
      return 16;
    default:
      return 0;
  }
}

// One slice from packed linear block rows to the GPU layout: rows padded to
// 32 blocks, and tiled for tiled formats.
void LayOutTextureSlice(const uint8_t* packed, uint32_t width, uint32_t height,
                        uint32_t format, uint8_t* out, size_t out_size) {
  const uint32_t block_bytes = TextureBlockBytes(format);
  const uint32_t block_bytes_log2 = block_bytes == 8 ? 3 : 4;
  const bool tiled = (format & 0x100) != 0;
  const uint32_t blocks_x = (width + 3) / 4;
  const uint32_t blocks_y = (height + 3) / 4;
  const uint32_t pitch = xe::align<uint32_t>(blocks_x, 32);
  for (uint32_t y = 0; y < blocks_y; ++y) {
    for (uint32_t x = 0; x < blocks_x; ++x) {
      const size_t offset =
          tiled ? size_t(TiledOffset2D(x, y, pitch, block_bytes_log2))
                : (size_t(y) * pitch + x) * block_bytes;
      if (offset + block_bytes <= out_size) {
        std::memcpy(out + offset,
                    packed + (size_t(y) * blocks_x + x) * block_bytes,
                    block_bytes);
      }
    }
  }
}

struct ModelMesh {
  uint32_t pass = 0;
  uint32_t vertex_count = 0;
  uint32_t index_count = 0;
  uint32_t uv_sets = 0;
  uint32_t stride = 0;
  // In the model's GPU data.
  uint32_t vb_offset = 0;
  uint32_t ib_offset = 0;
  // 24-byte draw records (6 words): type 1 binds a texture {1, slot, then
  // two halfwords: the texture's index and another}, type 3 is a color
  // parameter {3, id, r, g, b, a}.
  std::vector<uint32_t> records;
};

struct ModelTexture {
  uint32_t format = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t size = 0;
  uint32_t slice_size = 0;
  uint32_t slices = 0;
  uint32_t offset = 0;
};

struct DecodedModel {
  std::array<uint32_t, 10> header = {};
  std::vector<ModelMesh> meshes;
  std::vector<ModelTexture> textures;
  // header[1] bytes: texture data, vertex buffers, index buffers.
  std::vector<uint8_t> gpu;
};

// A model block (little-endian): the header {header size, GPU data size,
// texture bytes, VB bytes, IB bytes, mesh count, texture count, VB offset, IB
// offset, ?}, two words, then per mesh {pass, ?, vertex count * 32, UV bits,
// 4 words}, a byte, draw records up to the vertex count, the position step
// and minimum, a 274-bit descriptor (3 6-bit position widths, base values
// and widths of the normal, weights, bone indices and color), the vertex
// stream, {index count, 0, index bits} and the index stream; then textures
// {GPU offset, size, 32-byte header, a byte, packed data unless XAM fills it
// from another asset}.
bool DecodeModel(std::span<const uint8_t> raw, DecodedModel* model) {
  if (raw.size() < 0x40) {
    return false;
  }
  for (size_t i = 0; i < model->header.size(); ++i) {
    model->header[i] = LoadLE32(&raw[4 * i]);
  }
  const uint32_t gpu_size = model->header[1];
  const uint32_t mesh_count = model->header[5];
  const uint32_t texture_count = model->header[6];
  if (!gpu_size || gpu_size > (16u << 20) || !mesh_count || mesh_count > 16 ||
      texture_count > 16) {
    return false;
  }
  model->gpu.assign(gpu_size, 0);
  const BitReader bits(raw);
  size_t cursor = 0x30;
  uint32_t vb_cursor = model->header[7];
  uint32_t ib_cursor = model->header[8];
  for (uint32_t m = 0; m < mesh_count; ++m) {
    if (cursor + 33 > raw.size()) {
      return false;
    }
    ModelMesh mesh;
    mesh.pass = LoadLE32(&raw[cursor]);
    const uint32_t vertex_bits_x32 = LoadLE32(&raw[cursor + 8]);
    const uint32_t uv_bits = LoadLE32(&raw[cursor + 12]);
    if (vertex_bits_x32 % 32 || uv_bits % 32 || uv_bits > 32 * 8) {
      return false;
    }
    const uint32_t vertex_count = vertex_bits_x32 / 32;
    size_t record = cursor + 33;
    while (record + 24 <= raw.size() &&
           LoadLE32(&raw[record]) != vertex_count) {
      const uint32_t type = LoadLE32(&raw[record]);
      if ((type != 1 && type != 3) || mesh.records.size() >= 19 * 6) {
        return false;
      }
      for (size_t i = 0; i < 6; ++i) {
        mesh.records.push_back(LoadLE32(&raw[record + 4 * i]));
      }
      record += 24;
    }
    if (record + 20 > raw.size()) {
      return false;
    }
    const float scale = LoadLE32Float(&raw[record + 4]);
    const float origin[3] = {LoadLE32Float(&raw[record + 8]),
                             LoadLE32Float(&raw[record + 12]),
                             LoadLE32Float(&raw[record + 16])};
    const size_t descriptor = (record + 20) * 8;
    uint32_t position_widths[3];
    for (uint32_t i = 0; i < 3; ++i) {
      position_widths[i] = bits.Read(descriptor + 6 * i, 6);
    }
    uint32_t words[8];
    for (uint32_t i = 0; i < 8; ++i) {
      words[i] = bits.Read(descriptor + 18 + 32 * i, 32);
    }
    // Normal, weights, bone indices and color: base value and delta width.
    const uint32_t attribute_bases[4] = {words[0], words[2], words[4],
                                         words[6]};
    const uint32_t attribute_widths[4] = {words[1], words[3], words[5],
                                          words[7]};
    uint32_t vertex_bits =
        position_widths[0] + position_widths[1] + position_widths[2] + uv_bits;
    for (uint32_t width : attribute_widths) {
      if (width > 32) {
        return false;
      }
      vertex_bits += width;
    }
    mesh.vertex_count = vertex_count;
    mesh.uv_sets = uv_bits / 32;
    mesh.stride = 28 + 4 * mesh.uv_sets;
    const size_t stream = descriptor + 274;
    if (stream + size_t(vertex_count) * vertex_bits > bits.size_bits() ||
        size_t(vb_cursor) + size_t(vertex_count) * mesh.stride > gpu_size) {
      return false;
    }
    // GPU vertices, big-endian: float3 position, the normal (11:11:10),
    // weights, bone indices and color words, and half2 UV sets.
    for (uint32_t v = 0; v < vertex_count; ++v) {
      size_t bit = stream + size_t(v) * vertex_bits;
      uint8_t* out = &model->gpu[vb_cursor + size_t(v) * mesh.stride];
      uint32_t q[3];
      for (uint32_t i = 0; i < 3; ++i) {
        q[i] = bits.Read(bit, position_widths[i]);
        bit += position_widths[i];
      }
      float position[3];
      DequantizeLatticePosition(q, scale, origin, position);
      for (uint32_t i = 0; i < 3; ++i) {
        StoreBE32Float(out + 4 * i, position[i]);
      }
      for (uint32_t i = 0; i < 4; ++i) {
        xe::store_and_swap<uint32_t>(
            out + 12 + 4 * i,
            attribute_bases[i] + bits.Read(bit, attribute_widths[i]));
        bit += attribute_widths[i];
      }
      for (uint32_t i = 0; i < mesh.uv_sets; ++i) {
        const uint32_t uv = bits.Read(bit + 32 * i, 32);
        xe::store_and_swap<uint16_t>(out + 28 + 4 * i, uint16_t(uv));
        xe::store_and_swap<uint16_t>(out + 30 + 4 * i, uint16_t(uv >> 16));
      }
    }
    const size_t vertices_end =
        (stream + size_t(vertex_count) * vertex_bits + 7) / 8;
    if (vertices_end + 8 > raw.size()) {
      return false;
    }
    const uint32_t index_count = LoadLE32(&raw[vertices_end]);
    const uint32_t index_bits = raw[vertices_end + 6] | raw[vertices_end + 7]
                                                            << 8;
    const size_t index_stream = (vertices_end + 8) * 8;
    if (index_count % 3 || !index_bits || index_bits > 16 ||
        index_stream + size_t(index_count) * index_bits > bits.size_bits() ||
        size_t(ib_cursor) + size_t(index_count) * 2 > gpu_size) {
      return false;
    }
    for (uint32_t i = 0; i < index_count; ++i) {
      const uint32_t index =
          bits.Read(index_stream + size_t(i) * index_bits, index_bits);
      if (index >= vertex_count) {
        return false;
      }
      xe::store_and_swap<uint16_t>(&model->gpu[ib_cursor + 2 * size_t(i)],
                                   uint16_t(index));
    }
    mesh.index_count = index_count;
    mesh.vb_offset = vb_cursor;
    mesh.ib_offset = ib_cursor;
    vb_cursor = xe::align<uint32_t>(vb_cursor + vertex_count * mesh.stride, 4);
    ib_cursor += index_count * 2;
    cursor = (index_stream + size_t(index_count) * index_bits + 7) / 8;
    model->meshes.push_back(std::move(mesh));
  }
  for (uint32_t t = 0; t < texture_count; ++t) {
    if (cursor + 41 > raw.size()) {
      return false;
    }
    ModelTexture texture;
    texture.offset = LoadLE32(&raw[cursor]);
    texture.size = LoadLE32(&raw[cursor + 4]);
    texture.format = LoadLE32(&raw[cursor + 8]);
    texture.width = LoadLE32(&raw[cursor + 12]);
    texture.height = LoadLE32(&raw[cursor + 16]);
    texture.slice_size = LoadLE32(&raw[cursor + 24]);
    texture.slices = LoadLE32(&raw[cursor + 28]);
    const uint32_t block_bytes = TextureBlockBytes(texture.format);
    if (!block_bytes || size_t(texture.offset) + texture.size > gpu_size ||
        !texture.slices || texture.slices > 64) {
      return false;
    }
    const size_t slice_packed = size_t((texture.width + 3) / 4) *
                                ((texture.height + 3) / 4) * block_bytes;
    const size_t packed = slice_packed * texture.slices;
    const size_t data = cursor + 41;
    // The header's first flag says the texture has no data of its own
    // (0x81978680): the head's placeholders, which facial features fill.
    const bool has_data =
        !(raw[cursor + 32] & 1) && data + packed <= raw.size();
    if (has_data) {
      for (uint32_t s = 0; s < texture.slices; ++s) {
        const size_t slice_offset =
            texture.offset + size_t(s) * texture.slice_size;
        if (slice_offset >= size_t(texture.offset) + texture.size) {
          break;
        }
        LayOutTextureSlice(
            &raw[data + s * slice_packed], texture.width, texture.height,
            texture.format, &model->gpu[slice_offset],
            std::min<size_t>(texture.slice_size,
                             texture.offset + texture.size - slice_offset));
      }
    }
    cursor = data + (has_data ? packed : 0);
    model->textures.push_back(texture);
  }
  // Seams (0x81971CA8): chunks of {count, base, bit width} and count values,
  // read as pairs of byte offsets into the vertex buffers; the second vertex
  // of each pair takes the position and the weights and bone indices of the
  // first, so vertices split between meshes or along texture seams stay
  // joined when the skeleton moves them. A chunk with an odd count ends the
  // list. A list that doesn't read leaves the vertices as they are.
  // This follows Kixenia's reading (davicarlos, github.com/davicarlos/kixenia,
  // src/xenia/kernel/xam/xam_avatar_assets.cc, ApplySeams).
  const size_t vertex_base = model->header[7];
  const size_t vertex_room = gpu_size - vertex_base;
  std::vector<std::pair<size_t, size_t>> seams;
  bool seams_read = false;
  while (cursor + 12 <= raw.size()) {
    const uint32_t count = LoadLE32(&raw[cursor]);
    const uint32_t base = LoadLE32(&raw[cursor + 4]);
    const uint32_t width = LoadLE32(&raw[cursor + 8]);
    const size_t end = cursor + size_t((uint64_t(count) * width + 0x67) >> 3);
    if (width > 32 || end > raw.size()) {
      break;
    }
    if (count & 1) {
      seams_read = true;
      break;
    }
    const size_t values = (cursor + 12) * 8;
    bool fits = true;
    for (uint32_t i = 0; i + 1 < count && fits; i += 2) {
      const size_t from =
          size_t(bits.Read(values + size_t(i) * width, width)) + base;
      const size_t to =
          size_t(bits.Read(values + size_t(i + 1) * width, width)) + base;
      fits = from + 24 <= vertex_room && to + 24 <= vertex_room;
      seams.emplace_back(from, to);
    }
    if (!fits) {
      break;
    }
    cursor = end;
  }
  if (!seams_read) {
    XELOGW("Avatars: a model's seams don't read; its vertices are as stored");
    return true;
  }
  uint8_t* vertices = &model->gpu[vertex_base];
  for (const auto& [from, to] : seams) {
    std::memmove(vertices + to, vertices + from, 12);
    std::memmove(vertices + to + 16, vertices + from + 16, 8);
  }
  return true;
}

// Applies a shape override (an STRB block 4) to the model it targets, in its
// GPU data: a nose, chin or ears reshape the head, a clothing item's hiding
// template hides the body under it. Sections of a 32-byte header {count, the
// size of the buffer they change, ?, the target's asset ID, 0, index bits}:
// for the index buffer, the triangles to hide; for the vertex buffer, the
// model mesh descriptor (position step and minimum, the 274-bit widths and
// bases) and records {VB byte offset, position, normal, weights, bone
// indices, color}, replacing those vertices.
void ApplyShapeOverride(std::span<const uint8_t> block,
                        const DecodedModel& model, uint32_t model_index,
                        uint8_t* gpu) {
  if (model.meshes.empty()) {
    return;
  }
  const uint32_t vb_size = model.header[3];
  const uint32_t ib_size = model.header[4];
  const uint32_t stride = model.meshes[0].stride;
  const BitReader bits(block);
  size_t offset = 0;
  while (offset + 32 <= block.size()) {
    const uint32_t count = LoadLE32(&block[offset]);
    const uint32_t buffer_size = LoadLE32(&block[offset + 4]);
    const uint32_t target = LoadLE32(&block[offset + 12]) & 0xFFFF;
    const uint32_t index_bits = LoadLE32(&block[offset + 28]);
    offset += 32;
    if (!count) {
      continue;
    }
    if (!index_bits || index_bits > 32) {
      return;
    }
    if (buffer_size != vb_size) {
      // Triangles to hide (made degenerate).
      const size_t data = offset * 8;
      if (data + size_t(count) * index_bits > bits.size_bits()) {
        return;
      }
      if (target == model_index && buffer_size == ib_size) {
        for (uint32_t i = 0; i < count; ++i) {
          const size_t triangle =
              bits.Read(data + size_t(i) * index_bits, index_bits);
          if (6 * triangle + 6 <= ib_size) {
            uint8_t* indices = gpu + model.header[8] + 6 * triangle;
            std::memcpy(indices + 2, indices, 2);
            std::memcpy(indices + 4, indices, 2);
          }
        }
      }
      offset = (data + size_t(count) * index_bits + 7) / 8;
      continue;
    }
    if (offset + 20 > block.size()) {
      return;
    }
    const float scale = LoadLE32Float(&block[offset]);
    const float origin[3] = {LoadLE32Float(&block[offset + 4]),
                             LoadLE32Float(&block[offset + 8]),
                             LoadLE32Float(&block[offset + 12])};
    const size_t descriptor = (offset + 16) * 8;
    uint32_t position_widths[3];
    for (uint32_t i = 0; i < 3; ++i) {
      position_widths[i] = bits.Read(descriptor + 6 * i, 6);
    }
    uint32_t words[8];
    for (uint32_t i = 0; i < 8; ++i) {
      words[i] = bits.Read(descriptor + 18 + 32 * i, 32);
    }
    uint32_t record_bits = index_bits + position_widths[0] +
                           position_widths[1] + position_widths[2];
    for (uint32_t i = 1; i < 8; i += 2) {
      if (words[i] > 32) {
        return;
      }
      record_bits += words[i];
    }
    const size_t stream = descriptor + 274;
    if (stream + size_t(count) * record_bits > bits.size_bits()) {
      return;
    }
    for (uint32_t v = 0; target == model_index && v < count; ++v) {
      size_t bit = stream + size_t(v) * record_bits;
      const uint32_t vertex_offset = bits.Read(bit, index_bits);
      bit += index_bits;
      if (vertex_offset % stride || vertex_offset + stride > vb_size) {
        continue;
      }
      uint8_t* out = gpu + model.header[7] + vertex_offset;
      uint32_t q[3];
      for (uint32_t i = 0; i < 3; ++i) {
        q[i] = bits.Read(bit, position_widths[i]);
        bit += position_widths[i];
      }
      float position[3];
      DequantizeLatticePosition(q, scale, origin, position);
      for (uint32_t i = 0; i < 3; ++i) {
        StoreBE32Float(out + 4 * i, position[i]);
      }
      // Normal, weights, bone indices, color.
      for (uint32_t i = 0; i < 4; ++i) {
        xe::store_and_swap<uint32_t>(
            out + 12 + 4 * i, words[2 * i] + bits.Read(bit, words[2 * i + 1]));
        bit += words[2 * i + 1];
      }
    }
    offset = (stream + size_t(count) * record_bits + 7) / 8;
  }
}

std::mutex model_cache_mutex;
// By pack as well: the system files can be installed after a disc's pack was
// used.
std::map<std::pair<const AvatarAssetPack*, uint32_t>,
         std::shared_ptr<const DecodedModel>>
    model_cache;

std::shared_ptr<const DecodedModel> GetModel(const AvatarAssetPack& pack,
                                             uint32_t index) {
  {
    std::lock_guard<std::mutex> lock(model_cache_mutex);
    auto it = model_cache.find({&pack, index});
    if (it != model_cache.end()) {
      return it->second;
    }
  }
  std::vector<uint8_t> raw;
  auto model = std::make_shared<DecodedModel>();
  if (!pack.ReadBlock(index, kStrbBlockModel, &raw) ||
      !DecodeModel(raw, model.get())) {
    XELOGE("Avatars: couldn't decode the model of asset {:04X} ({})", index,
           pack.GetName(index));
    model.reset();
  }
  std::lock_guard<std::mutex> lock(model_cache_mutex);
  if (model_cache.size() >= 96) {
    model_cache.clear();
  }
  model_cache[{&pack, index}] = model;
  return model;
}

// A hairstyle's hat variant is the hair asset its record links to.
uint32_t HatHairVariant(const AvatarAssetPack& pack, uint32_t index) {
  const AvatarAssetPack::Record* record = pack.GetRecord(index);
  return record && record->slots == kSlotHair &&
                 record->linked_slots == kSlotHair &&
                 pack.GetRecord(record->linked_index)
             ? record->linked_index
             : index;
}

// An avatar manifest item: a component (from 0x120, 32 bytes each: slots,
// the 16-byte asset ID, 3 custom colors) or a facial feature (from 0x0C: the
// slots and the asset ID's first 12 bytes; textures have 16 more bytes).
struct ManifestItem {
  uint32_t slots = 0;
  uint32_t index = 0;
  // A title's custom asset (an index into BuildAvatarAssets' custom assets).
  int32_t custom = -1;
  // An item given by a title or bought, kept as content.
  bool stored = false;
  std::array<uint8_t, 16> asset_id = {};
  std::array<uint32_t, 3> custom_colors = {};
};

struct ParsedManifest {
  std::vector<ManifestItem> components;
  std::vector<ManifestItem> features;
  // Skin, hair, lips, eyes, eyebrows, eye shadow, facial hair, face paint 1
  // and 2 (ARGB).
  std::array<uint32_t, 9> colors = {};
};

// An asset ID: {index << 16 | gender, the pack's 8 bytes, ...}.
bool IsPackAssetId(const AvatarAssetPack& pack, const uint8_t* id) {
  // The first byte's top bits differ between manifests and the TOC header.
  const uint8_t* ns = pack.id_namespace();
  return (id[4] & 0x3F) == (ns[0] & 0x3F) && !std::memcmp(id + 5, ns + 1, 7);
}

ParsedManifest ParseManifest(const AvatarAssetPack& pack,
                             std::span<const uint8_t> manifest) {
  ParsedManifest parsed;
  for (size_t i = 0; i < parsed.colors.size(); ++i) {
    parsed.colors[i] = xe::load_and_swap<uint32_t>(&manifest[0xFC + 4 * i]);
  }
  auto accept = [&](uint32_t slots, const uint8_t* id, ManifestItem* item) {
    const uint32_t index = xe::load_and_swap<uint32_t>(id) >> 16;
    const AvatarAssetPack::Record* record = pack.GetRecord(index);
    if (!record || record->slots != slots) {
      XELOGW("Avatars: no asset {:08X} with slots {:X} in the pack",
             xe::load_and_swap<uint32_t>(id), slots);
      return false;
    }
    item->slots = slots;
    item->index = index;
    return true;
  };
  for (size_t offset = 0x0C; offset + 16 <= 0xFC;) {
    const uint32_t slots = xe::load_and_swap<uint32_t>(&manifest[offset]);
    if (slots >= 0x2000 && !(slots & (slots - 1)) &&
        IsPackAssetId(pack, &manifest[offset + 4])) {
      ManifestItem item;
      std::memcpy(item.asset_id.data(), &manifest[offset], 16);
      if (accept(slots, &manifest[offset + 4], &item)) {
        parsed.features.push_back(item);
      }
      offset += 16;
    } else {
      offset += 4;
    }
  }
  int32_t custom_count = 0;
  for (size_t offset = 0x120; offset + 32 <= 0x300; offset += 32) {
    const uint32_t slots = xe::load_and_swap<uint32_t>(&manifest[offset]);
    if (!slots) {
      break;
    }
    ManifestItem item;
    std::memcpy(item.asset_id.data(), &manifest[offset], 16);
    for (size_t i = 0; i < 3; ++i) {
      item.custom_colors[i] =
          xe::load_and_swap<uint32_t>(&manifest[offset + 20 + 4 * i]);
    }
    if (xe::load_and_swap<uint32_t>(&manifest[offset + 4]) ==
        kCustomAssetMarker) {
      item.slots = slots;
      item.custom = custom_count++;
      parsed.components.push_back(item);
    } else if (IsPackAssetId(pack, &manifest[offset + 4]) &&
               accept(slots, &manifest[offset + 4], &item)) {
      parsed.components.push_back(item);
    } else if (avatar_award::Source(&manifest[offset]) ==
                   avatar_award::kSourceAward ||
               avatar_award::Source(&manifest[offset]) ==
                   avatar_award::kSourceMarketplace) {
      item.slots = slots;
      item.stored = true;
      parsed.components.push_back(item);
    }
  }
  return parsed;
}

void QuaternionMultiply(const float a[4], const float b[4], float out[4]) {
  out[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
  out[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
  out[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
  out[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
}

// A prop's skeleton, its STRB block 5: a 0x1C-byte header, then the bone count,
// the quantizations of their positions and rotations and a record per bone, the
// parent and three indices into each lattice, in the model's space
// (0x81970830). Ported from Kixenia (https://github.com/davicarlos/kixenia,
// src/xenia/kernel/xam/xam_avatar_assets.cc, ReadSkeletonStream, LinkBones and
// LocalizeBones).
bool ReadPropSkeleton(std::span<const uint8_t> block,
                      std::vector<AvatarBone>* bones) {
  constexpr size_t kHeaderSize = 0x1C;
  constexpr size_t kRecordsBit = 0x144;
  bones->clear();
  if (block.size() <= kHeaderSize) {
    return false;
  }
  const BitReader bits(block.subspan(kHeaderSize));
  struct Quantization {
    float scale;
    float origin[3];
    uint32_t width[3];
  } quantizations[2];
  size_t record_bits = 8;
  for (uint32_t q = 0; q < 2; ++q) {
    const size_t at = 0x20 + q * 0x92;
    auto read_float = [&](size_t bit) {
      const uint32_t value = bits.Read(bit, 32);
      float result;
      std::memcpy(&result, &value, sizeof(result));
      return result;
    };
    quantizations[q].scale = read_float(at);
    for (uint32_t i = 0; i < 3; ++i) {
      quantizations[q].origin[i] = read_float(at + 0x20 + i * 0x20);
      quantizations[q].width[i] = bits.Read(at + 0x80 + i * 6, 6);
      if (quantizations[q].width[i] > 32) {
        return false;
      }
      record_bits += quantizations[q].width[i];
    }
  }
  const uint32_t count = bits.Read(0, 32);
  if (!count || count > kAvatarMaxBones ||
      kRecordsBit + count * record_bits > bits.size_bits()) {
    return false;
  }
  bones->resize(count);
  size_t at = kRecordsBit;
  for (uint32_t i = 0; i < count; ++i) {
    AvatarBone& bone = (*bones)[i];
    bone.parent = uint8_t(bits.Read(at, 8));
    at += 8;
    float values[2][3];
    for (uint32_t q = 0; q < 2; ++q) {
      uint32_t index[3];
      for (uint32_t k = 0; k < 3; ++k) {
        index[k] = bits.Read(at, quantizations[q].width[k]);
        at += quantizations[q].width[k];
      }
      DequantizeLatticePosition(index, quantizations[q].scale,
                                quantizations[q].origin, values[q]);
    }
    std::copy_n(values[0], 3, bone.model_position);
    // The rotation is its axis times half its angle (0x81970110).
    const float* v = values[1];
    const float angle = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    const float s = angle != 0.0f ? std::sin(angle) / angle : 0.0f;
    for (uint32_t k = 0; k < 3; ++k) {
      bone.model_rotation[k] = v[k] * s;
    }
    bone.model_rotation[3] = std::cos(angle);
  }
  for (uint32_t i = 0; i < count; ++i) {
    AvatarBone& bone = (*bones)[i];
    // 0x8196F260: a bone's child is the last one that names it as its parent,
    // and the siblings go down from there.
    bone.first_child = 0xFF;
    uint32_t last = 0xFF;
    for (uint32_t j = count; j-- > i + 1;) {
      if ((*bones)[j].parent != i) {
        continue;
      }
      if (last == 0xFF) {
        bone.first_child = uint8_t(j);
      } else {
        (*bones)[last].next_sibling = uint8_t(j);
      }
      last = j;
    }
    if (last != 0xFF) {
      (*bones)[last].next_sibling = 0xFF;
    }
    // 0x8196F520: its place relative to its parent.
    if (!i || bone.parent >= count) {
      bone.next_sibling = 0xFF;
      std::copy_n(bone.model_position, 3, bone.local_position);
      std::copy_n(bone.model_rotation, 4, bone.local_rotation);
      continue;
    }
    const AvatarBone& parent = (*bones)[bone.parent];
    const float* p = parent.model_rotation;
    const float inverse[4] = {-p[0], -p[1], -p[2], p[3]};
    const float offset[4] = {bone.model_position[0] - parent.model_position[0],
                             bone.model_position[1] - parent.model_position[1],
                             bone.model_position[2] - parent.model_position[2],
                             0.0f};
    float turned[4], position[4];
    QuaternionMultiply(inverse, offset, turned);
    QuaternionMultiply(turned, p, position);
    std::copy_n(position, 3, bone.local_position);
    QuaternionMultiply(inverse, bone.model_rotation, bone.local_rotation);
  }
  return true;
}

// The color parameter words of an ARGB color.
void SetColorRecord(uint32_t* record, uint32_t argb) {
  for (uint32_t i = 0; i < 3; ++i) {
    record[2 + i] = FloatBits(float((argb >> (16 - 8 * i)) & 0xFF) / 255.0f);
  }
}

// Parameter 0x1B, the light on a part's edges and its strength: xam has one
// for each of 18 skin colors and takes the nearest's (0x81967E08).
void SetRimLightRecord(uint32_t* record, uint32_t skin) {
  static constexpr struct {
    uint32_t skin;
    uint32_t light;
  } kRimLights[] = {
      {0x653C23, 0x68402F}, {0xC69D71, 0x8C7869}, {0xE8DCDD, 0x828282},
      {0x5C3C1A, 0x774740}, {0xAF8049, 0x896846}, {0xE5CAB9, 0x82736B},
      {0x3B240D, 0x482D24}, {0x8C5D2E, 0x6D472E}, {0xD4AD8E, 0x82746B},
      {0xCAB7B7, 0x837876}, {0xD19C76, 0x7B6859}, {0xC6AB71, 0x847159},
      {0xDDA593, 0x8C6B68}, {0xCD864D, 0x815036}, {0xB88C4C, 0x7B6F4D},
      {0xD1886B, 0x735052}, {0xC36F3C, 0x766155}, {0x9B733E, 0x75573E},
  };
  uint32_t light = 0;
  int32_t nearest = INT32_MAX;
  for (const auto& entry : kRimLights) {
    int32_t distance = 0;
    for (uint32_t shift = 0; shift < 24; shift += 8) {
      const int32_t difference = int32_t((entry.skin >> shift) & 0xFF) -
                                 int32_t((skin >> shift) & 0xFF);
      distance += difference * difference;
    }
    if (distance < nearest) {
      nearest = distance;
      light = entry.light;
    }
  }
  SetColorRecord(record, light);
  record[5] = FloatBits(1.6f);
}

// Where a facial feature texture goes in the head's textures (as its pixel
// shader layers them): by the texture asset's kind.
int32_t HeadTextureSlot(uint32_t texture_details) {
  switch (texture_details) {
    case 5:  // Face paint, wrinkles.
      return 0;
    case 3:  // Facial hair.
      return 1;
    case 2:  // Eyebrows.
      return 2;
    case 1:  // Eyes.
      return 3;
    case 0:  // Mouth.
      return 4;
    case 4:  // Eye shadow.
      return 5;
    default:
      return -1;
  }
}

}  // namespace

const AvatarAssetPack* AvatarAssetPack::Get() {
  // The console's own. Its assets are those of the discs' packs, exported
  // again: the same IDs, and the same models but for six, one item's colors
  // and four animations. It alone has the dashboard's animations.
  if (cvars::avatar_asset_pack_path.empty()) {
    if (const AvatarAssetPack* pack = GetFromSystemFiles()) {
      return pack;
    }
  }
  // Packs stay loaded once found (callers keep pointers into them). The
  // installed ones and avatar_asset_pack_path are checked once, each title's
  // disc once, for a more complete pack.
  static std::mutex mutex;
  static std::vector<std::unique_ptr<AvatarAssetPack>> packs;
  static size_t best_present = 0;
  static size_t installed_present = 0;
  static bool host_checked = false;
  static bool path_given = false;
  static uint32_t disc_checked_title = UINT32_MAX;
  std::lock_guard<std::mutex> lock(mutex);
  const uint32_t title_id = kernel_state()->title_id();
  const bool check_host = !host_checked;
  const bool check_disc =
      !path_given && title_id && title_id != disc_checked_title;
  if (!check_host && !check_disc) {
    return packs.empty() ? nullptr : packs.back().get();
  }
  host_checked = true;
  if (check_disc) {
    disc_checked_title = title_id;
  }
  struct Candidate {
    std::string source;
    // The package's name, to install a disc's copy under; empty if installed.
    std::string package;
    std::unique_ptr<AvatarAssetPack> pack;
    size_t present = 0;
  };
  std::vector<Candidate> candidates;
  auto add = [&candidates](std::string source, std::string package,
                           std::vector<uint8_t> data) {
    std::vector<uint8_t> toc;
    auto loaded = std::make_unique<AvatarAssetPack>();
    if (!ExtractToc(std::move(data), &toc) || !loaded->Load(std::move(toc))) {
      return false;
    }
    size_t present = 0;
    for (const Record& record : loaded->records_) {
      present += record.strb_offset != 0;
    }
    candidates.push_back(
        {std::move(source), std::move(package), std::move(loaded), present});
    return true;
  };
  std::vector<uint8_t> data;
  // Where installing the system avatar package puts its files.
  const std::filesystem::path installed =
      kernel_state()->emulator()->content_root() / "0000000000000000" /
      "FFFE07DF" / "00008000";
  if (check_host) {
    if (!cvars::avatar_asset_pack_path.empty()) {
      path_given = true;
      const std::string path =
          xe::strip_pii(xe::path_to_utf8(cvars::avatar_asset_pack_path));
      if (!ReadHostFile(cvars::avatar_asset_pack_path, &data) ||
          !add(path, std::string(), std::move(data))) {
        XELOGE("Avatars: no avatar asset pack in {}", path);
      }
    } else {
      std::error_code ec;
      for (const auto& entry :
           std::filesystem::directory_iterator(installed, ec)) {
        const std::filesystem::path toc = entry.path() / "AvatarAssetPack.toc";
        if (entry.is_directory(ec) && ReadHostFile(toc, &data) &&
            add(xe::strip_pii(xe::path_to_utf8(toc)), std::string(),
                std::move(data))) {
          installed_present =
              std::max(installed_present, candidates.back().present);
        }
      }
    }
  }
  if (check_disc && !path_given) {
    // Discs with Kinect system updates carry the system package, and Kinect
    // Sports has a copy of its own.
    static const struct {
      const char* package;
      const char* path;
    } kDiscPacks[] = {
        {"FFFE07DF00000002", "game:\\$SystemUpdate\\FFFE07DF00000002"},
        {"AvatarAssetPack", "game:\\AvatarAssetPack"},
    };
    for (const auto& disc_pack : kDiscPacks) {
      if (ReadGuestFile(disc_pack.path, &data)) {
        add(disc_pack.path, disc_pack.package, std::move(data));
      }
    }
  }
  // A disc's pack is installed when it has more assets than the installed
  // ones, so titles whose discs don't carry one have avatars too.
  for (const Candidate& disc : candidates) {
    if (disc.package.empty() || disc.present <= installed_present) {
      continue;
    }
    const std::filesystem::path folder = installed / disc.package;
    const std::filesystem::path file = folder / "AvatarAssetPack.toc";
    const std::filesystem::path temporary = folder / "AvatarAssetPack.toc.tmp";
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    bool written = false;
    if (FILE* f = xe::filesystem::OpenFile(temporary, "wb")) {
      written = std::fwrite(disc.pack->toc_.data(), 1, disc.pack->toc_.size(),
                            f) == disc.pack->toc_.size();
      written = std::fclose(f) == 0 && written;
    }
    if (written) {
      std::filesystem::rename(temporary, file, ec);
      written = !ec;
    }
    if (written) {
      installed_present = disc.present;
      XELOGI("Avatars: installed the avatar asset pack from {} to {}",
             disc.source, xe::strip_pii(xe::path_to_utf8(file)));
    } else {
      XELOGW("Avatars: couldn't install the avatar asset pack to {}",
             xe::strip_pii(xe::path_to_utf8(file)));
    }
  }
  // The most complete one, if it has more than the one in use.
  auto best = std::max_element(candidates.begin(), candidates.end(),
                               [](const Candidate& a, const Candidate& b) {
                                 return a.present < b.present;
                               });
  if (best != candidates.end() && best->present > best_present) {
    XELOGI("Avatars: asset pack from {}: {} assets", best->source,
           best->present);
    best_present = best->present;
    packs.push_back(std::move(best->pack));
  } else if (packs.empty() && check_host) {
    XELOGW("Avatars: no avatar asset pack yet, avatars will be empty");
  }
  return packs.empty() ? nullptr : packs.back().get();
}

const AvatarAssetPack* AvatarAssetPack::GetFromSystemFiles() {
  // Stays loaded once found, as callers keep pointers into it. Until then it's
  // looked for each time, since the files can be installed between titles.
  static std::mutex mutex;
  static std::unique_ptr<AvatarAssetPack> pack;
  static bool unreadable = false;
  std::lock_guard<std::mutex> lock(mutex);
  if (pack || unreadable) {
    return pack.get();
  }
  std::vector<uint8_t> data;
  std::vector<uint8_t> toc;
  if (!ReadHostFile(kernel_state()->emulator()->system_files_path() / "sysext" /
                        "Content" / "0000000000000000" / "FFFE07DF" /
                        "00008000" / "FFFE07DF00000002",
                    &data)) {
    return nullptr;
  }
  auto loaded = std::make_unique<AvatarAssetPack>();
  if (!ExtractToc(std::move(data), &toc) || !loaded->Load(std::move(toc))) {
    XELOGE("Avatars: the installed system files' avatar package doesn't read");
    unreadable = true;
    return nullptr;
  }
  pack = std::move(loaded);
  XELOGI("Avatars: asset pack from the installed system files");
  return pack.get();
}

bool AvatarAssetPack::Load(std::vector<uint8_t> toc) {
  if (toc.size() < kLaterTocHeaderSize) {
    return false;
  }
  if (!std::memcmp(toc.data(), kLaterTocMagic, sizeof(kLaterTocMagic))) {
    header_size_ = kLaterTocHeaderSize;
    record_size_ = kLaterTocRecordSize;
  } else if (std::memcmp(toc.data(), kTocMagic, sizeof(kTocMagic))) {
    return false;
  }
  toc_ = std::move(toc);
  const uint32_t count = xe::load_and_swap<uint32_t>(&toc_[0x1C]);
  for (uint32_t i = 0; i < count; ++i) {
    const size_t offset = header_size_ + size_t(i) * record_size_;
    if (offset + record_size_ > toc_.size()) {
      break;
    }
    const uint8_t* r = &toc_[offset];
    Record record;
    record.slots = xe::load_and_swap<uint32_t>(r);
    record.gender = r[4];
    record.style = r[5];
    record.flags = r[6];
    record.subcategory = xe::load_and_swap<uint32_t>(r + 0x98);
    record.linked_slots = xe::load_and_swap<uint32_t>(r + 0x9C);
    record.linked_index = xe::load_and_swap<uint32_t>(r + 0xA0) >> 16;
    // The last two words.
    const uint32_t strb = xe::load_and_swap<uint32_t>(r + record_size_ - 8);
    const uint32_t size = xe::load_and_swap<uint32_t>(r + record_size_ - 4);
    std::vector<StrbBlock> blocks;
    if (strb && size >= 0x20 && size_t(strb) + size <= toc_.size() &&
        ParseStrb(std::span<const uint8_t>(&toc_[strb], size), &blocks)) {
      record.strb_offset = strb;
      record.strb_size = size;
      // Metadata v2: {2, gender, i32 type, u32 details, i32 category, u8
      // skeleton version}, little-endian.
      for (const StrbBlock& block : blocks) {
        if (block.id == kStrbBlockMetadata && block.length >= 10 &&
            toc_[strb + block.offset] == 2) {
          record.type = int32_t(LoadLE32(&toc_[strb + block.offset + 2]));
          record.details = LoadLE32(&toc_[strb + block.offset + 6]);
          break;
        }
      }
    }
    records_.push_back(record);
  }
  gpu_sizes_.assign(records_.size(), UINT32_MAX);
  return !records_.empty();
}

std::string AvatarAssetPack::GetName(uint32_t index) const {
  if (index >= records_.size()) {
    return std::string();
  }
  // The first of 13 localized names (UTF-16BE).
  const size_t record = header_size_ + size_t(index) * record_size_;
  const uint32_t offset = xe::load_and_swap<uint32_t>(&toc_[record + 0xBC]);
  std::string name;
  for (size_t i = offset; i + 1 < toc_.size() && name.size() < 64; i += 2) {
    const uint16_t c = xe::load_and_swap<uint16_t>(&toc_[i]);
    if (!c) {
      break;
    }
    name.push_back(c < 0x80 ? char(c) : '?');
  }
  return name;
}

bool AvatarAssetPack::MatchesEnumFilter(uint32_t index, uint32_t slots,
                                        uint8_t gender, uint32_t flags) const {
  if (index >= records_.size()) {
    return false;
  }
  const uint8_t* r = &toc_[header_size_ + size_t(index) * record_size_];
  // Flags byte: 1 offered in the avatar editor, 2 never listed.
  if ((r[6] & 2) || (!(r[6] & 1) && !(flags & 2))) {
    return false;
  }
  const uint32_t record_slots = xe::load_and_swap<uint32_t>(r);
  if ((flags & 4) ? record_slots != slots : !(record_slots & slots)) {
    return false;
  }
  const uint8_t record_gender = (flags & 0x10) ? r[5] : r[4];
  return (flags & 8) ? record_gender == gender : (record_gender & gender) != 0;
}

void AvatarAssetPack::WriteEnumRecord(uint32_t index, uint32_t language,
                                      bool with_name, uint8_t* out) const {
  std::memset(out, 0, kAvatarEnumRecordSize);
  if (index >= records_.size()) {
    return;
  }
  const uint8_t* r = &toc_[header_size_ + size_t(index) * record_size_];
  // The asset ID {slots, index << 16 | gender, the pack's 8 bytes with their
  // top four bits set to 0xC}.
  std::memcpy(out, r, 4);
  xe::store_and_swap<uint32_t>(out + 4, index << 16 | r[4]);
  std::memcpy(out + 8, id_namespace(), 8);
  out[8] = (out[8] & 0x0F) | 0xC0;
  std::memcpy(out + 0x10, r, 4);
  out[0x14] = r[4];
  out[0x15] = r[5];
  xe::store_and_swap<uint32_t>(out + 0x18, r[6]);
  std::memcpy(out + 0x1C, r + 7, 0x91);
  std::memcpy(out + 0xC0, r + 0x98, 0x24);
  std::memcpy(out + 0x164, r + record_size_ - 8, 8);
  const uint32_t version = xe::load_and_swap<uint32_t>(&toc_[0x20]);
  out[0x2C0] = uint8_t(uint64_t(1) << ((version - 1) & 0x3F));
  if (!with_name) {
    return;
  }
  // 13 names by language; one a record lacks, or past them, is the second
  // (English).
  uint32_t name = 0;
  if (language < 13) {
    name = xe::load_and_swap<uint32_t>(r + 0xBC + 4 * language);
  }
  if (!name && language >= 2) {
    name = xe::load_and_swap<uint32_t>(r + 0xC0);
  }
  if (name && name < toc_.size()) {
    std::memcpy(out + 0xE4, &toc_[name],
                std::min<size_t>(0x80, toc_.size() - name));
    out[0x162] = 0;
    out[0x163] = 0;
  }
}

bool AvatarAssetPack::FindBlock(uint32_t index, uint32_t block_id,
                                size_t* offset, size_t* length) const {
  const Record* record = GetRecord(index);
  if (!record) {
    return false;
  }
  std::vector<StrbBlock> blocks;
  ParseStrb(
      std::span<const uint8_t>(&toc_[record->strb_offset], record->strb_size),
      &blocks);
  for (const StrbBlock& block : blocks) {
    if (block.id == block_id) {
      *offset = record->strb_offset + block.offset;
      *length = block.length;
      return true;
    }
  }
  return false;
}

bool AvatarAssetPack::ReadBlock(uint32_t index, uint32_t block_id,
                                std::vector<uint8_t>* out) const {
  const Record* record = GetRecord(index);
  return record &&
         ReadStrbBlock(std::span<const uint8_t>(&toc_[record->strb_offset],
                                                record->strb_size),
                       block_id, out);
}

uint32_t AvatarAssetPack::GetModelGpuSize(uint32_t index) const {
  std::lock_guard<std::mutex> lock(gpu_sizes_mutex_);
  if (index >= gpu_sizes_.size()) {
    return 0;
  }
  if (gpu_sizes_[index] == UINT32_MAX) {
    // The model header is in the first chunk.
    size_t offset, length;
    std::vector<uint8_t> first_chunk;
    gpu_sizes_[index] = FindBlock(index, kStrbBlockModel, &offset, &length) &&
                                DecompressAssetData(std::span<const uint8_t>(
                                                        &toc_[offset], length),
                                                    &first_chunk, 1) &&
                                first_chunk.size() >= 8
                            ? LoadLE32(&first_chunk[4])
                            : 0;
  }
  return gpu_sizes_[index];
}

bool BuildAvatarAssets(std::span<const uint8_t> manifest,
                       uint32_t component_mask, AvatarAssets* out,
                       std::span<const std::vector<uint8_t>> custom_assets) {
  out->models.clear();
  out->gpu_data.clear();
  out->prop_skeleton.clear();
  out->prop_animation.clear();
  const AvatarAssetPack* pack = AvatarAssetPack::Get();
  if (!pack || manifest.size() < kAvatarManifestSize) {
    return false;
  }
  const ParsedManifest parsed = ParseManifest(*pack, manifest);
  // The body first, then the head, then the rest as the manifest lists them.
  std::vector<const ManifestItem*> components;
  // The containers of the items that aren't in the pack.
  std::map<const ManifestItem*, std::vector<uint8_t>> stored_items;
  auto item_strb =
      [&](const ManifestItem& item) -> const std::vector<uint8_t>* {
    if (item.custom >= 0) {
      return size_t(item.custom) < custom_assets.size()
                 ? &custom_assets[item.custom]
                 : nullptr;
    }
    const auto it = stored_items.find(&item);
    return it != stored_items.end() ? &it->second : nullptr;
  };
  for (const ManifestItem& item : parsed.components) {
    if (!item.stored || !(item.slots & component_mask)) {
      continue;
    }
    std::vector<uint8_t> strb;
    if (ReadStoredAvatarItemFile(item.asset_id.data(), kStoredAvatarItemAsset,
                                 &strb)) {
      stored_items.emplace(&item, std::move(strb));
    } else {
      XELOGW("Avatars: item {:08X}{:08X} of title {:08X} isn't stored",
             item.slots, xe::load_and_swap<uint32_t>(&item.asset_id[4]),
             avatar_award::TitleId(item.asset_id.data()));
    }
  }
  for (uint32_t first : {kSlotBody, kSlotHead, 0u}) {
    for (const ManifestItem& item : parsed.components) {
      const bool is_first = item.slots == kSlotBody || item.slots == kSlotHead;
      if ((first ? item.slots == first : !is_first) &&
          (item.slots & component_mask) &&
          (item.custom >= 0 || item.stored
               ? item_strb(item) != nullptr
               : pack->GetRecord(item.index)->type == 1)) {
        components.push_back(&item);
      }
    }
  }
  // With a hat among the parts asked for, xam draws the second model of the
  // hair, a flatter one that fits under it (0x819669A0). The avatar keeps its
  // hairstyle, so the full hair is back when the hat comes off, and hair asked
  // for without the hat (the Avatar Editor's pictures of the hairstyles) is
  // the full one.
  const bool wears_hat = std::any_of(
      components.begin(), components.end(),
      [](const ManifestItem* item) { return (item->slots & kSlotHat) != 0; });
  for (const ManifestItem* item : components) {
    const bool under_hat = wears_hat && item->slots == kSlotHair;
    std::shared_ptr<const DecodedModel> model;
    // Null for the pack's items.
    const std::vector<uint8_t>* strb = item_strb(*item);
    if (strb) {
      // A title's own; empty ones (Kinect Sports' clothes for its sports
      // outfits) only hide the body. Or a stored one.
      std::vector<uint8_t> raw;
      auto decoded = std::make_shared<DecodedModel>();
      // Hair with only one model keeps it under a hat.
      if (((under_hat && ReadStrbBlock(*strb, kStrbBlockModel, &raw, 1)) ||
           ReadStrbBlock(*strb, kStrbBlockModel, &raw)) &&
          DecodeModel(raw, decoded.get())) {
        model = decoded;
      }
    } else {
      // xam joins an item with the ones its record links to when it reads it
      // (0x8196A500), so a hairstyle's second model is its hat variant's.
      model = GetModel(
          *pack, under_hat ? HatHairVariant(*pack, item->index) : item->index);
    }
    if (!model) {
      continue;
    }
    if (item->slots & kAvatarSlotProp) {
      // 0x81966C98: a prop has a skeleton of its own and may have an
      // animation for the avatar to play with it.
      std::vector<uint8_t> skeleton;
      if (!strb || !ReadStrbBlock(*strb, kStrbBlockSkeleton, &skeleton) ||
          !ReadPropSkeleton(skeleton, &out->prop_skeleton)) {
        XELOGW("Avatars: a prop without a skeleton");
        continue;
      }
      ReadStrbBlock(*strb, kStrbBlockAnimation, &out->prop_animation);
    }
    AvatarAssetModel result;
    result.slots = item->slots;
    result.asset_id = item->asset_id;
    result.custom_colors = item->custom_colors;
    std::copy_n(model->header.begin(), result.header.size(),
                result.header.begin());
    // Texture fetch constants address 4 KB units.
    const uint32_t base =
        xe::align<uint32_t>(uint32_t(out->gpu_data.size()), 0x1000);
    out->gpu_data.resize(base + model->gpu.size());
    std::memcpy(&out->gpu_data[base], model->gpu.data(), model->gpu.size());
    result.gpu_offset = base;
    result.vb_offset = base + model->header[7];
    result.ib_offset = base + model->header[8];
    std::vector<ModelTexture> textures = model->textures;
    if (item->slots & kSlotHead) {
      // The face's shape: nose, chin and ears.
      for (const ManifestItem& feature : parsed.features) {
        std::vector<uint8_t> block;
        if (pack->GetRecord(feature.index)->type == 3 &&
            pack->ReadBlock(feature.index, kStrbBlockShapeOverrides, &block)) {
          ApplyShapeOverride(block, *model, item->index, &out->gpu_data[base]);
        }
      }
    }
    if (item->slots & kSlotBody) {
      // The clothes' hiding templates: the body under them hidden, or pulled
      // in where it would show through.
      for (const ManifestItem* other : components) {
        std::vector<uint8_t> block;
        bool found;
        if (const std::vector<uint8_t>* other_strb = item_strb(*other)) {
          // Items that aren't in the pack carry theirs.
          found = ReadStrbBlock(*other_strb, kStrbBlockShapeOverrides, &block);
        } else {
          const AvatarAssetPack::Record* record = pack->GetRecord(other->index);
          found = record->linked_slots == kSlotHidingTemplate &&
                  pack->ReadBlock(record->linked_index,
                                  kStrbBlockShapeOverrides, &block);
        }
        if (found) {
          ApplyShapeOverride(block, *model, item->index, &out->gpu_data[base]);
        }
      }
    }
    if (item->slots & kSlotHead) {
      // XAM fills the head's empty textures with the facial features: their
      // assets are slices of packed 128x64 masks (the head declares
      // placeholders of the same size).
      for (const ManifestItem& feature : parsed.features) {
        const AvatarAssetPack::Record* record = pack->GetRecord(feature.index);
        const int32_t slot = HeadTextureSlot(record->details);
        std::vector<uint8_t> data;
        if (record->type != 2 || slot < 0 || slot >= int32_t(textures.size()) ||
            !pack->ReadBlock(feature.index, kStrbBlockTexture, &data) ||
            data.size() < 33) {
          continue;
        }
        ModelTexture& texture = textures[slot];
        ModelTexture asset;
        asset.format = LoadLE32(&data[0]);
        asset.width = LoadLE32(&data[4]);
        asset.height = LoadLE32(&data[8]);
        asset.slice_size = LoadLE32(&data[16]);
        asset.slices = LoadLE32(&data[20]);
        const uint32_t block_bytes = TextureBlockBytes(asset.format);
        const size_t slice_packed = size_t((asset.width + 3) / 4) *
                                    ((asset.height + 3) / 4) * block_bytes;
        if (asset.format != texture.format || !block_bytes ||
            size_t(asset.slice_size) * asset.slices > texture.size ||
            33 + slice_packed * asset.slices > data.size()) {
          XELOGW("Avatars: facial feature {} doesn't fit the head",
                 pack->GetName(feature.index));
          continue;
        }
        for (uint32_t s = 0; s < asset.slices; ++s) {
          LayOutTextureSlice(&data[33 + s * slice_packed], asset.width,
                             asset.height, asset.format,
                             &out->gpu_data[base + texture.offset +
                                            size_t(s) * asset.slice_size],
                             asset.slice_size);
        }
        texture.width = asset.width;
        texture.height = asset.height;
        texture.slice_size = asset.slice_size;
        texture.slices = asset.slices;
      }
    }
    for (const ModelTexture& texture : textures) {
      result.textures.push_back({texture.format, texture.width, texture.height,
                                 texture.size, 0, texture.slice_size, 0, 1,
                                 texture.slices, base + texture.offset, 0});
    }
    // The tint colors (parameters 0x16-0x18): skin for the body, the hair
    // color for hair, the item's color table (or the manifest's custom
    // colors) otherwise. The head's parameters 0xD-0x15 are the manifest's
    // 9 colors.
    std::array<uint32_t, 3> tints = {};
    if (item->slots & kSlotBody) {
      tints.fill(parsed.colors[0]);
    } else if (item->slots & kSlotHair) {
      tints.fill(parsed.colors[1]);
    } else if (item->custom_colors[0] || item->custom_colors[1] ||
               item->custom_colors[2]) {
      tints = item->custom_colors;
    } else {
      // {u32 count, then entries of 3 {color, ?}}, little-endian.
      std::vector<uint8_t> table;
      if ((strb ? ReadStrbBlock(*strb, kStrbBlockColorTable, &table)
                : pack->ReadBlock(item->index, kStrbBlockColorTable, &table)) &&
          table.size() >= 28 && LoadLE32(&table[0])) {
        for (size_t i = 0; i < 3; ++i) {
          tints[i] = LoadLE32(&table[4 + 8 * i]);
        }
      }
    }
    for (const ModelMesh& mesh : model->meshes) {
      std::array<uint8_t, 512> batch = {};
      auto* words = reinterpret_cast<xe::be<uint32_t>*>(batch.data());
      words[0] = mesh.pass;
      for (size_t r = 0; r + 6 <= mesh.records.size(); r += 6) {
        uint32_t record[6];
        std::copy_n(&mesh.records[r], 6, record);
        if (record[0] == 1) {
          // Halfwords, so the texture's index stays first (titles read it
          // as one; Kinect Adventures crashed on the other's 0xFFFF).
          record[2] = (record[2] << 16) | (record[2] >> 16);
        } else if (record[0] == 3) {
          if (record[1] >= 0xD && record[1] <= 0x15) {
            SetColorRecord(record, parsed.colors[record[1] - 0xD]);
          } else if (record[1] >= 0x16 && record[1] <= 0x18) {
            SetColorRecord(record, tints[record[1] - 0x16]);
          } else if (record[1] == 0x1B) {
            // The light on a part's edges, the same for every part (found
            // through davicarlos's Kixenia, github.com/davicarlos/kixenia,
            // src/xenia/kernel/xam/xam_avatar_assets.cc, QueueParts).
            SetRimLightRecord(record, parsed.colors[0]);
          }
        }
        for (size_t i = 0; i < 6; ++i) {
          words[1 + r + i] = record[i];
        }
      }
      words[121] = mesh.index_count / 3;
      words[122] = mesh.vertex_count;
      words[123] = mesh.uv_sets;
      words[124] = mesh.stride;
      words[125] = 2;
      words[126] = base + mesh.vb_offset;
      words[127] = base + mesh.ib_offset;
      result.batches.push_back(batch);
    }
    out->models.push_back(std::move(result));
  }
  return !out->models.empty();
}

void FlipAvatarAssetsHandedness(AvatarAssets* assets) {
  std::vector<uint32_t> done;
  for (const AvatarAssetModel& model : assets->models) {
    for (const auto& batch : model.batches) {
      auto* words = reinterpret_cast<const xe::be<uint32_t>*>(batch.data());
      const uint32_t vertex_count = words[122];
      const uint32_t stride = words[124];
      const uint32_t vb = words[126];
      if (stride < 16 ||
          std::find(done.begin(), done.end(), vb) != done.end() ||
          size_t(vb) + size_t(vertex_count) * stride >
              assets->gpu_data.size()) {
        continue;
      }
      done.push_back(vb);
      for (uint32_t v = 0; v < vertex_count; ++v) {
        uint8_t* vertex = &assets->gpu_data[vb + size_t(v) * stride];
        // The position's z (a big-endian float) and the top 10-bit field
        // of the 11:11:10 normal.
        vertex[8] ^= 0x80;
        const uint32_t normal = xe::load_and_swap<uint32_t>(vertex + 12);
        xe::store_and_swap<uint32_t>(
            vertex + 12,
            ((0u - (normal >> 22)) & 0x3FF) << 22 | (normal & 0x3FFFFF));
      }
    }
  }
}

namespace {

// Height and weight, after Kixenia's reading (davicarlos, Kixenia's Xenia
// Edge copy, src/xenia/kernel/xam/xam_avatar_assets.cc: ScaleStockSkeleton,
// ScaleBones, FillWeightFactors and its tables), checked against xam
// 17559's avatarcore: 0x81975C00 and the functions it calls, the tables at
// 0x816333B0 to 0x816335AC. xam also scales the heavier tables by 0.6
// (0x815F87FC) before using them, which Kixenia's port does not.

using BodyFactors = std::array<std::array<float, 4>, 72>;

BodyFactors UnitBodyFactors() {
  BodyFactors factors;
  for (auto& f : factors) {
    f = {1.0f, 1.0f, 1.0f, 1.0f};
  }
  return factors;
}

// 0x81974E10: each bone's scale times 1 + (factor - 1) * amount, and the
// root's local position by the root's factor. The amount is held to [0, 1]
// by two compares, so a NaN counts as 1.
void ApplyBodyFactors(const BodyFactors& factors, float amount,
                      AvatarBodyScale* scale) {
  if (amount < 0.0f) {
    amount = 0.0f;
  } else if (!(amount <= 1.0f)) {
    amount = 1.0f;
  }
  for (size_t i = 0; i < factors.size(); ++i) {
    for (size_t k = 0; k < 4; ++k) {
      scale->bones[i][k] *= (factors[i][k] - 1.0f) * amount + 1.0f;
    }
  }
  for (size_t k = 0; k < 4; ++k) {
    scale->root_position[k] *= (factors[0][k] - 1.0f) * amount + 1.0f;
  }
}

// The bones the weight changes and their factors, one table per body type
// and direction: the hips (bone 4), the legs (7, 9, 13, 17), the spine
// (10), the chest (18), the head (24) and the arms (26, 27, 29, 30, 32, 35).
struct WeightTable {
  std::array<float, 4> hips, legs, spine, chest, head, arms;
};
// 0x81974EE8 and 0x81975018.
constexpr WeightTable kHeavierMale = {
    {1.6f, 1.6f, 2.2f, 1.0f}, {1.5f, 1.0f, 1.5f, 1.0f},
    {1.8f, 1.0f, 1.9f, 1.0f}, {1.5f, 1.0f, 1.4f, 1.0f},
    {1.9f, 1.0f, 1.5f, 1.0f}, {1.0f, 1.5f, 1.5f, 1.0f}};
constexpr WeightTable kHeavierFemale = {
    {1.5f, 1.5f, 2.0f, 1.0f}, {1.6f, 1.0f, 1.6f, 1.0f},
    {1.6f, 1.0f, 2.0f, 1.0f}, {1.6f, 1.0f, 1.6f, 1.0f},
    {2.0f, 1.0f, 1.6f, 1.0f}, {1.0f, 1.6f, 1.6f, 1.0f}};
// 0x81975140 and 0x81975270, for skinning before version 3 and after.
constexpr WeightTable kThinnerMaleOld = {
    {0.8f, 1.0f, 0.9f, 1.0f}, {0.7f, 1.0f, 0.7f, 1.0f},
    {0.6f, 1.0f, 0.6f, 1.0f}, {0.9f, 1.0f, 0.8f, 1.0f},
    {0.7f, 1.0f, 0.7f, 1.0f}, {1.0f, 0.7f, 0.7f, 1.0f}};
constexpr WeightTable kThinnerMale = {
    {0.84f, 1.0f, 0.92f, 1.0f}, {0.76f, 1.0f, 0.76f, 1.0f},
    {0.68f, 1.0f, 0.68f, 1.0f}, {0.92f, 1.0f, 0.84f, 1.0f},
    {0.76f, 1.0f, 0.76f, 1.0f}, {1.0f, 0.76f, 0.76f, 1.0f}};
constexpr WeightTable kThinnerFemaleOld = {
    {0.65f, 1.0f, 0.7f, 1.0f}, {0.7f, 1.0f, 0.7f, 1.0f},
    {0.7f, 1.0f, 0.5f, 1.0f},  {0.8f, 1.0f, 0.7f, 1.0f},
    {0.7f, 1.0f, 0.7f, 1.0f},  {1.0f, 0.7f, 0.7f, 1.0f}};
constexpr WeightTable kThinnerFemale = {
    {0.79f, 1.0f, 0.82f, 1.0f}, {0.82f, 1.0f, 0.82f, 1.0f},
    {0.82f, 1.0f, 0.7f, 1.0f},  {0.88f, 1.0f, 0.82f, 1.0f},
    {0.82f, 1.0f, 0.82f, 1.0f}, {1.0f, 0.82f, 0.82f, 1.0f}};
// How much of a heavier table is used (0x815F87FC).
constexpr float kHeavierShare = 0.6f;

BodyFactors WeightFactors(const WeightTable& table, bool heavier) {
  BodyFactors factors = UnitBodyFactors();
  factors[4] = table.hips;
  for (size_t bone : {7, 9, 13, 17}) {
    factors[bone] = table.legs;
  }
  factors[10] = table.spine;
  factors[18] = table.chest;
  factors[24] = table.head;
  for (size_t bone : {26, 27, 29, 30, 32, 35}) {
    factors[bone] = table.arms;
  }
  if (heavier) {
    for (auto& f : factors) {
      for (float& value : f) {
        value = (value - 1.0f) * kHeavierShare + 1.0f;
      }
    }
  }
  return factors;
}

}  // namespace

AvatarBodyScale GetAvatarBodyScale(float weight, float height,
                                   uint8_t body_type, bool old_skinning) {
  AvatarBodyScale scale;
  scale.bones = UnitBodyFactors();
  scale.root_position = {1.0f, 1.0f, 1.0f, 1.0f};
  // The height: the root (bone 0) and bone 19 (0x819753A0 and 0x819753F0).
  BodyFactors factors = UnitBodyFactors();
  if (height < 0.0f) {
    factors[0] = {0.9f, 0.9f, 0.9f, 1.0f};
    factors[19] = {1.05f, 1.05f, 1.05f, 1.0f};
    ApplyBodyFactors(factors, -height, &scale);
  } else {
    factors[0] = {1.1f, 1.1f, 1.1f, 1.0f};
    factors[19] = {0.9f, 0.9f, 0.9f, 1.0f};
    ApplyBodyFactors(factors, height, &scale);
  }
  // Then the weight, by body type.
  if (body_type == 1) {
    if (weight < 0.0f) {
      ApplyBodyFactors(
          WeightFactors(old_skinning ? kThinnerMaleOld : kThinnerMale, false),
          -weight, &scale);
    } else {
      ApplyBodyFactors(WeightFactors(kHeavierMale, true), weight, &scale);
    }
  } else if (body_type == 2) {
    if (weight > 0.0f) {
      ApplyBodyFactors(WeightFactors(kHeavierFemale, true), weight, &scale);
    } else {
      ApplyBodyFactors(
          WeightFactors(old_skinning ? kThinnerFemaleOld : kThinnerFemale,
                        false),
          -weight, &scale);
    }
  }
  return scale;
}

namespace {

// Animations, ported from Kixenia (davicarlos, Kixenia's Xenia Edge copy,
// src/xenia/kernel/xam/xam_avatar_assets.cc: LoadAnimation,
// ReadAnimationTracks, ReadAnimationPairs and ReadAnimationQuantization),
// checked against xam 17559's avatarcore (0x81968390 and the readers it
// calls from 0x81977310).

// The lattice steps track values are quantized to, the same the vertex
// positions use (0x81A975B4, set up at 0x81A70E98): 2, sqrt(6) * 2/3 and
// sqrt(3).
constexpr float kAnimationLatticeStep[3] = {2.0f, 1.63299316f, 1.73205081f};

// The title's animation object: three lists of tracks (+0, +0x2BEC and
// +0x57D8), a list of pairs (+0x591C), the header fields (+0x5964 to
// +0x5984), the size of the data and where it goes (+0x5988, +0x598C).
constexpr size_t kAnimationBodyTracks = 0;
constexpr size_t kAnimationSecondTracks = 0x2BEC;
constexpr size_t kAnimationThirdTracks = 0x57D8;
constexpr size_t kAnimationPairs = 0x591C;
constexpr size_t kAnimationDataSize = 0x5988;
constexpr size_t kQuantizationSize = 0x34;

void StoreBE32(uint8_t* p, uint32_t value) {
  xe::store_and_swap<uint32_t>(p, value);
}

// A track's quantization (0x81976D78): +0 its scale, +4 the steps (the
// scale times the lattice's), +0x10 the origin and +0x28 the bit widths of
// its three values.
void ReadAnimationQuantization(const BitReader& bits, size_t at, uint8_t* out) {
  const uint32_t scale_bits = bits.Read(at, 32);
  float scale;
  std::memcpy(&scale, &scale_bits, sizeof(scale));
  StoreBE32(out, scale_bits);
  for (uint32_t i = 0; i < 3; ++i) {
    StoreBE32Float(out + 4 + i * 4, scale * kAnimationLatticeStep[i]);
    StoreBE32(out + 0x10 + i * 4, bits.Read(at + 0x20 + i * 0x20, 32));
    StoreBE32(out + 0x28 + i * 4, bits.Read(at + 0x80 + i * 6, 6));
  }
}

// A list of tracks (0x81977218 with 0x819770F0, three quantizations a
// track; 0x81977010 with 0x81976F18, two), read from the first
// stream_size bytes of its part of the data: +0 the part's first word, +4
// the count, +8 the bits a key frame takes (the sum of every width), +0xC
// the tracks, the last one read first.
bool ReadAnimationTracks(std::span<const uint8_t> data, size_t stream_size,
                         uint32_t max_count, uint32_t per_track, uint8_t* out) {
  // xam fails a part shorter than the read: its stream read (0x8197AB40)
  // copies what there is and reports failure unless it got every byte.
  if (data.size() < stream_size) {
    return false;
  }
  const BitReader bits(data.subspan(0, stream_size));
  StoreBE32(out, bits.Read(0, 32));
  const uint32_t count = bits.Read(0x20, 32);
  if (count > max_count) {
    return false;
  }
  StoreBE32(out + 4, count);
  const size_t track_size = per_track * kQuantizationSize;
  const size_t track_bits = per_track * 0x92;
  uint32_t key_bits = 0;
  for (uint32_t k = 0; k < count; ++k) {
    uint8_t* track = out + 0xC + (count - 1 - k) * track_size;
    for (uint32_t q = 0; q < per_track; ++q) {
      uint8_t* quantization = track + q * kQuantizationSize;
      ReadAnimationQuantization(bits, 0x40 + k * track_bits + q * 0x92,
                                quantization);
      for (uint32_t w = 0; w < 3; ++w) {
        key_bits += xe::load_and_swap<uint32_t>(quantization + 0x28 + w * 4);
      }
    }
  }
  StoreBE32(out + 8, key_bits);
  return true;
}

// The pairs (0x81976E58 with 0x81976CB0), from the first 0x30 bytes of the
// last part: +0 its first word, +4 the count, +8 the sum of the pairs' second
// values, +0xC the pairs of 12 bytes, the last one read first, each with its
// second value first.
bool ReadAnimationPairs(std::span<const uint8_t> data, uint8_t* out) {
  // A shorter part fails, as for the tracks.
  if (data.size() < 0x30) {
    return false;
  }
  const BitReader bits(data.subspan(0, 0x30));
  StoreBE32(out, bits.Read(0, 32));
  const uint32_t count = bits.Read(0x20, 32);
  // The room before the header fields holds 5.
  if (count > 5) {
    return false;
  }
  StoreBE32(out + 4, count);
  uint32_t sum = 0;
  for (uint32_t k = 0; k < count; ++k) {
    uint8_t* pair = out + 0xC + (count - 1 - k) * 0xC;
    StoreBE32(pair + 4, bits.Read(0x40 + k * 0x40, 32));
    const uint32_t second = bits.Read(0x60 + k * 0x40, 32);
    StoreBE32(pair, second);
    sum += second;
  }
  StoreBE32(out + 8, sum);
  return true;
}

// For the other handedness, 0x81977310 negates, in every slot of the track
// lists (counted or not), the z of the first quantization's step and origin
// and the x and y of the second's.
void FlipAnimationTracks(uint8_t* tracks, uint32_t slots, size_t track_size) {
  auto negate = [](uint8_t* p) {
    StoreBE32Float(p, -xe::load_and_swap<float>(p));
  };
  for (uint32_t i = 0; i < slots; ++i) {
    uint8_t* first = tracks + 0xC + i * track_size;
    uint8_t* second = first + kQuantizationSize;
    negate(first + 0xC);
    negate(first + 0x18);
    for (size_t offset : {0x4, 0x8, 0x10, 0x14}) {
      negate(second + offset);
    }
  }
}

}  // namespace

bool LoadAvatarAnimation(const uint8_t* id, uint8_t* animation,
                         std::span<uint8_t> data, bool flip,
                         AvatarAnimationInfo* info) {
  const AvatarAssetPack* pack = AvatarAssetPack::Get();
  if (!pack || !IsPackAssetId(*pack, id + 4)) {
    return false;
  }
  // {slots, index << 16 | gender, the pack's 8 bytes}; the record's own
  // slots must agree.
  const uint32_t index = xe::load_and_swap<uint32_t>(id + 4) >> 16;
  const AvatarAssetPack::Record* record = pack->GetRecord(index);
  if (!record) {
    // The dashboard's own animations (its idles and the sleeping avatar) are
    // only in the system files' package; discs' packages, which
    // avatar_asset_pack_path can name, leave their places empty.
    pack = AvatarAssetPack::GetFromSystemFiles();
    if (!pack || !IsPackAssetId(*pack, id + 4)) {
      return false;
    }
    record = pack->GetRecord(index);
  }
  std::vector<uint8_t> block;
  if (!record || record->slots != xe::load_and_swap<uint32_t>(id) ||
      !pack->ReadBlock(index, kStrbBlockAnimation, &block)) {
    return false;
  }
  if (info) {
    info->found = true;
  }
  return ReadAvatarAnimation(block, animation, data, flip, info);
}

bool ReadAvatarAnimation(std::span<const uint8_t> block, uint8_t* animation,
                         std::span<uint8_t> data, bool flip,
                         AvatarAnimationInfo* info) {
  if (block.size() < 0x28) {
    return false;
  }
  // 0x81977310: a 0x28-byte header (the data's size at bit 0x120), then the
  // data, copied whole to the title's buffer; the key frames stay packed for
  // the title's avatar library to play.
  const BitReader header(std::span<const uint8_t>(block.data(), 0x28));
  const uint32_t size = header.Read(0x120, 32);
  if (size > data.size() || 0x28 + size_t(size) > block.size()) {
    if (info) {
      info->size = size;
    }
    return false;
  }
  StoreBE32(animation + kAnimationDataSize, size);
  static const std::pair<uint32_t, uint32_t> kFields[] = {
      {0x00, 0x5964}, {0x20, 0x5968}, {0x40, 0x596C},
      {0x60, 0x5970}, {0xA0, 0x5978}, {0x80, 0x5974},
      {0xC0, 0x597C}, {0xE0, 0x5984}, {0x100, 0x5980}};
  for (const auto& [bit, offset] : kFields) {
    StoreBE32(animation + offset, header.Read(bit, 32));
  }
  std::memcpy(data.data(), block.data() + 0x28, size);
  // The data's parts end at +0x597C, +0x5980 and +0x5984.
  const std::span<const uint8_t> body(block.data() + 0x28, size);
  const uint32_t first = xe::load_and_swap<uint32_t>(animation + 0x597C);
  const uint32_t second = xe::load_and_swap<uint32_t>(animation + 0x5980);
  const uint32_t third = xe::load_and_swap<uint32_t>(animation + 0x5984);
  if (first > second || second > third || third > size ||
      !ReadAnimationTracks(body.subspan(0, first), 0xF6E, 0x48, 3,
                           animation + kAnimationBodyTracks) ||
      !ReadAnimationTracks(body.subspan(first, second - first), 0xF6E, 0x48, 3,
                           animation + kAnimationSecondTracks) ||
      !ReadAnimationTracks(body.subspan(second, third - second), 0x76, 3, 2,
                           animation + kAnimationThirdTracks) ||
      !ReadAnimationPairs(body.subspan(third), animation + kAnimationPairs)) {
    return false;
  }
  if (flip) {
    FlipAnimationTracks(animation + kAnimationBodyTracks, 0x48,
                        3 * kQuantizationSize);
    FlipAnimationTracks(animation + kAnimationSecondTracks, 0x48,
                        3 * kQuantizationSize);
    FlipAnimationTracks(animation + kAnimationThirdTracks, 3,
                        2 * kQuantizationSize);
  }
  if (info) {
    info->size = size;
    info->tracks[0] =
        xe::load_and_swap<uint32_t>(animation + kAnimationBodyTracks + 4);
    info->tracks[1] =
        xe::load_and_swap<uint32_t>(animation + kAnimationSecondTracks + 4);
    info->tracks[2] =
        xe::load_and_swap<uint32_t>(animation + kAnimationThirdTracks + 4);
    info->pairs = xe::load_and_swap<uint32_t>(animation + kAnimationPairs + 4);
  }
  return true;
}

bool SetAvatarManifestCustomAsset(std::span<uint8_t> manifest,
                                  std::span<const uint8_t> strb,
                                  uint32_t address,
                                  std::span<const uint32_t> colors) {
  // Its slots from the metadata (a component's details).
  std::vector<StrbBlock> blocks;
  uint32_t slots = 0;
  if (manifest.size() < kAvatarManifestSize || !ParseStrb(strb, &blocks)) {
    return false;
  }
  for (const StrbBlock& block : blocks) {
    if (block.id == kStrbBlockMetadata && block.length >= 10 &&
        strb[block.offset] == 2 && LoadLE32(&strb[block.offset + 2]) == 1) {
      slots = LoadLE32(&strb[block.offset + 6]);
    }
  }
  if (!slots || (slots & (kSlotHead | kSlotBody))) {
    return false;
  }
  // It replaces the components sharing its slots.
  std::vector<std::array<uint8_t, 32>> entries;
  for (size_t offset = 0x120; offset + 32 <= 0x300; offset += 32) {
    const uint32_t entry_slots = xe::load_and_swap<uint32_t>(&manifest[offset]);
    if (!entry_slots) {
      break;
    }
    if (!(entry_slots & slots & 0x7FFFFF)) {
      std::array<uint8_t, 32> entry;
      std::memcpy(entry.data(), &manifest[offset], 32);
      entries.push_back(entry);
    }
  }
  std::array<uint8_t, 32> custom = {};
  xe::store_and_swap<uint32_t>(&custom[0], slots);
  xe::store_and_swap<uint32_t>(&custom[4], kCustomAssetMarker);
  xe::store_and_swap<uint32_t>(&custom[8], address);
  xe::store_and_swap<uint32_t>(&custom[12], uint32_t(strb.size()));
  xe::store_and_swap<uint32_t>(&custom[16], slots << 16);
  for (size_t i = 0; i < std::min<size_t>(colors.size(), 3); ++i) {
    xe::store_and_swap<uint32_t>(&custom[20 + 4 * i], colors[i]);
  }
  entries.push_back(custom);
  if (entries.size() > (0x300 - 0x120) / 32) {
    return false;
  }
  std::fill(&manifest[0x120], &manifest[0x300], uint8_t(0));
  for (size_t i = 0; i < entries.size(); ++i) {
    std::memcpy(&manifest[0x120 + 32 * i], entries[i].data(), 32);
  }
  return true;
}

std::vector<std::pair<uint32_t, uint32_t>> GetAvatarManifestCustomAssets(
    std::span<const uint8_t> manifest) {
  std::vector<std::pair<uint32_t, uint32_t>> assets;
  for (size_t offset = 0x120;
       manifest.size() >= kAvatarManifestSize && offset + 32 <= 0x300;
       offset += 32) {
    if (!xe::load_and_swap<uint32_t>(&manifest[offset])) {
      break;
    }
    if (xe::load_and_swap<uint32_t>(&manifest[offset + 4]) ==
        kCustomAssetMarker) {
      assets.emplace_back(xe::load_and_swap<uint32_t>(&manifest[offset + 8]),
                          xe::load_and_swap<uint32_t>(&manifest[offset + 12]));
    }
  }
  return assets;
}

void GetAvatarAssetsSizes(uint32_t component_mask, uint32_t* result_size,
                          uint32_t* gpu_size) {
  // With props the console adds room for one's skeleton and animation
  // (0x81967628).
  *result_size =
      kResultSize + (component_mask & kAvatarSlotProp ? kAvatarPropSize : 0);
  *gpu_size = 0;
  const AvatarAssetPack* pack = AvatarAssetPack::Get();
  if (!pack) {
    return;
  }
  // The room the console's xam gives each slot, which is what items that aren't
  // in the pack are made to fit.
  static constexpr uint32_t kSlotSizes[] = {
      0x53800, 0x12C00, 0xE000, 0x14400, 0xF000, 0xD400, 0xA400,
      0x6800,  0x8400,  0x5C00, 0x5800,  0x5C00, 0x19000};
  // The largest model of each slot.
  uint32_t total = 0x1000;
  for (uint32_t bit = 0; bit < 24; ++bit) {
    const uint32_t slot = 1u << bit;
    if (!(component_mask & slot)) {
      continue;
    }
    uint32_t largest = bit < std::size(kSlotSizes) ? kSlotSizes[bit] : 0;
    const auto& records = pack->records();
    for (uint32_t i = 0; i < records.size(); ++i) {
      if (records[i].strb_offset && records[i].type == 1 &&
          (records[i].slots & slot)) {
        largest = std::max(largest, pack->GetModelGpuSize(i));
      }
    }
    total += xe::align<uint32_t>(largest, 0x1000);
  }
  *gpu_size = total;
}

bool PutAvatarBodyFirst(std::span<uint8_t> manifest) {
  if (manifest.size() < kAvatarManifestSize ||
      xe::load_and_swap<uint32_t>(&manifest[0x120]) != kSlotHead ||
      xe::load_and_swap<uint32_t>(&manifest[0x140]) != kSlotBody) {
    return false;
  }
  std::swap_ranges(manifest.begin() + 0x120, manifest.begin() + 0x140,
                   manifest.begin() + 0x140);
  return true;
}

uint8_t GetAvatarManifestBodyType(std::span<const uint8_t> manifest) {
  if (manifest.size() < kAvatarManifestSize) {
    return 1;
  }
  for (size_t offset = 0x120; offset + 32 <= 0x300; offset += 32) {
    const uint32_t slots = xe::load_and_swap<uint32_t>(&manifest[offset]);
    if (!slots) {
      break;
    }
    if (slots == kSlotBody) {
      // The body's asset ID ends with its gender.
      const uint16_t gender =
          xe::load_and_swap<uint16_t>(&manifest[offset + 6]);
      return gender == 2 ? 2 : 1;
    }
  }
  return 1;
}

namespace {
// A manifest's facial features: shapes (chin, nose, ears), then textures
// (mouth, eyes, eyebrows, facial hair, eye shadow, face paint).
constexpr uint32_t kFeatureShapeSlots[] = {0x100000, 0x80000, 0x200000};
constexpr uint32_t kFeatureTextureSlots[] = {0x8000,  0x2000,  0x4000,
                                             0x10000, 0x40000, 0x20000};

bool IsFeatureSlots(uint32_t slots) {
  return slots >= 0x2000 && slots < 0x400000;
}

// The slots an item occupies, for items replacing each other.
uint32_t OccupiedSlots(const AvatarAssetPack::Record& record) {
  return record.slots & 0x7FFFFF;
}
}  // namespace

bool ReadAvatarManifest(std::span<const uint8_t> manifest,
                        AvatarDescription* avatar) {
  const AvatarAssetPack* pack = AvatarAssetPack::Get();
  if (!pack || manifest.size() < kAvatarManifestSize) {
    return false;
  }
  *avatar = AvatarDescription();
  const ParsedManifest parsed = ParseManifest(*pack, manifest);
  avatar->gender = GetAvatarManifestBodyType(manifest);
  uint32_t bits = xe::load_and_swap<uint32_t>(&manifest[4]);
  std::memcpy(&avatar->weight, &bits, sizeof(bits));
  bits = xe::load_and_swap<uint32_t>(&manifest[8]);
  std::memcpy(&avatar->height, &bits, sizeof(bits));
  avatar->colors = parsed.colors;
  for (const ManifestItem& item : parsed.features) {
    avatar->items.push_back(item.index);
  }
  for (const ManifestItem& item : parsed.components) {
    if (item.slots == kSlotHead || item.slots == kSlotBody ||
        item.custom >= 0 || item.stored) {
      continue;
    }
    // Hair under a hat is the hat variant a hairstyle links to.
    uint32_t index = item.index;
    const auto& records = pack->records();
    for (uint32_t i = 0; i < records.size(); ++i) {
      if (i != index && HatHairVariant(*pack, i) == index) {
        index = i;
        break;
      }
    }
    avatar->items.push_back(index);
  }
  return true;
}

bool WriteAvatarManifest(const AvatarDescription& avatar,
                         std::span<uint8_t> manifest) {
  const AvatarAssetPack* pack = AvatarAssetPack::Get();
  if (!pack || manifest.size() < kAvatarManifestSize) {
    return false;
  }
  std::fill(manifest.begin(), manifest.end(), uint8_t(0));
  uint8_t id_namespace[8];
  std::memcpy(id_namespace, pack->id_namespace(), 8);
  id_namespace[0] |= 0xC0;
  auto store_id = [&](size_t offset, uint32_t slots, uint32_t index) {
    const AvatarAssetPack::Record* record = pack->GetRecord(index);
    xe::store_and_swap<uint32_t>(&manifest[offset], slots);
    xe::store_and_swap<uint32_t>(&manifest[offset + 4],
                                 index << 16 | (record ? record->gender : 3));
    std::memcpy(&manifest[offset + 8], id_namespace, 8);
  };
  StoreBE32Float(&manifest[4], avatar.weight);
  StoreBE32Float(&manifest[8], avatar.height);
  auto find = [&](uint32_t slots) -> const uint32_t* {
    for (const uint32_t& index : avatar.items) {
      const AvatarAssetPack::Record* record = pack->GetRecord(index);
      if (record && record->slots == slots) {
        return &index;
      }
    }
    return nullptr;
  };
  // Facial features: shapes {slots, ID} (16 bytes), then textures {slots,
  // ID, 1.0, 0...} (32 bytes).
  size_t offset = 0x0C;
  for (uint32_t slots : kFeatureShapeSlots) {
    if (const uint32_t* index = find(slots)) {
      store_id(offset, slots, *index);
      offset += 16;
    }
  }
  for (uint32_t slots : kFeatureTextureSlots) {
    if (const uint32_t* index = find(slots)) {
      store_id(offset, slots, *index);
      StoreBE32Float(&manifest[offset + 16], 1.0f);
      offset += 32;
    }
  }
  for (size_t i = 0; i < avatar.colors.size(); ++i) {
    xe::store_and_swap<uint32_t>(&manifest[0xFC + 4 * i], avatar.colors[i]);
  }
  // Components {slots, ID (its last word the slots << 16), 3 custom colors}:
  // the body (record 0 or 1) at 0x120 and the head (record 2) at 0x140, where
  // the console's avatar library keeps them and where its body type check
  // reads the body, then the rest. The hairstyle stays itself with a hat too,
  // as xam (0x8196D1B0) leaves it: the Avatar Editor takes the hats off the
  // random avatars it offers and keeps the hair. Up to 4 clothes again in
  // reverse at 0x300, which the avatar goes back to when what covers them
  // comes off.
  struct Component {
    uint32_t slots;
    uint32_t index;
  };
  std::vector<Component> clothes;
  for (uint32_t index : avatar.items) {
    const AvatarAssetPack::Record* record = pack->GetRecord(index);
    if (!record || record->type != 1 || IsFeatureSlots(record->slots)) {
      continue;
    }
    clothes.push_back({record->slots, index});
  }
  std::vector<Component> components = {
      {kSlotBody, avatar.gender == 2 ? 1u : 0u}, {kSlotHead, 2}};
  components.insert(components.end(), clothes.begin(), clothes.end());
  offset = 0x120;
  for (const Component& component : components) {
    if (offset + 32 > 0x300) {
      break;
    }
    store_id(offset, component.slots, component.index);
    xe::store_and_swap<uint32_t>(&manifest[offset + 16], component.slots << 16);
    offset += 32;
  }
  offset = 0x300;
  for (auto it = clothes.rbegin(); it != clothes.rend() && offset < 0x380;
       ++it) {
    store_id(offset, it->slots, it->index);
    xe::store_and_swap<uint32_t>(&manifest[offset + 16], it->slots << 16);
    offset += 32;
  }
  return true;
}

void SetAvatarItem(AvatarDescription* avatar, uint32_t index) {
  const AvatarAssetPack* pack = AvatarAssetPack::Get();
  const AvatarAssetPack::Record* record =
      pack ? pack->GetRecord(index) : nullptr;
  if (!record) {
    return;
  }
  RemoveAvatarItems(avatar, OccupiedSlots(*record));
  avatar->items.push_back(index);
}

void RemoveAvatarItems(AvatarDescription* avatar, uint32_t slots) {
  const AvatarAssetPack* pack = AvatarAssetPack::Get();
  if (!pack) {
    return;
  }
  std::erase_if(avatar->items, [pack, slots](uint32_t index) {
    const AvatarAssetPack::Record* record = pack->GetRecord(index);
    return !record || (OccupiedSlots(*record) & slots);
  });
}

std::vector<uint32_t> GetAvatarEditorItems(std::span<const uint32_t> slots,
                                           uint8_t gender) {
  std::vector<uint32_t> items;
  const AvatarAssetPack* pack = AvatarAssetPack::Get();
  if (!pack) {
    return items;
  }
  const auto& records = pack->records();
  for (uint32_t i = 0; i < records.size(); ++i) {
    const AvatarAssetPack::Record& r = records[i];
    if (r.strb_offset && r.type >= 1 && r.type <= 3 && (r.flags & 1) &&
        (r.gender == gender || r.gender == 3) &&
        std::find(slots.begin(), slots.end(), r.slots) != slots.end()) {
      items.push_back(i);
    }
  }
  return items;
}

namespace {
// What xam's random avatar generator (0x8197FF28) draws from. The tables and
// the rules are from davicarlos's Kixenia (github.com/davicarlos/kixenia,
// src/xenia/kernel/xam/xam_avatar_assets.cc, BSD-3).

// The chance in percent that a male and a female avatar wear a part of each
// kind (0x816343C0), the kind being the lowest of the part's slots.
struct RandomPartChance {
  uint32_t slot;
  uint8_t male, female;
};
constexpr RandomPartChance kRandomFeatures[] = {
    {0x2000, 100, 100},   {0x4000, 100, 100},   {0x8000, 100, 100},
    {0x10000, 10, 0},     {0x20000, 20, 40},    {0x80000, 100, 100},
    {0x100000, 100, 100}, {0x200000, 100, 100},
};
constexpr RandomPartChance kRandomWearables[] = {
    {0x40, 20, 5},    {0x4, 100, 100}, {0x8, 100, 100}, {0x10, 100, 100},
    {0x20, 100, 100}, {0x80, 5, 5},    {0x100, 10, 10}, {0x200, 5, 20},
    {0x400, 1, 75},   {0x800, 5, 75},
};
// The weight and the height (0x816345D8, 0x816345EC).
constexpr float kRandomBodySteps[] = {-1.0f, -0.5f, 0.0f, 0.5f, 1.0f};
// Skin (0x81634658).
constexpr uint32_t kRandomSkin[] = {
    0xFF6E4124, 0xFFD7AA71, 0xFF64411B, 0xFFBE8749, 0xFF98652F, 0xFFE6BC8E,
    0xFFE3A976, 0xFFD7B971, 0xFFF0B393, 0xFFDE914D, 0xFFC7984C, 0xFFA87D3F,
};
// Lips (0x81634A60).
constexpr uint32_t kRandomLips[] = {
    0xFFFD6A68, 0xFFE58995, 0xFFD59282, 0xFFD00E0E, 0xFFC65265, 0xFFB56157,
    0xFFAD2D2D, 0xFF9F5D69, 0xFF83463F, 0xFFCF8562, 0xFFEB7D80, 0xFFEFC28B,
    0xFF875741, 0xFFF5686B, 0xFFECA853, 0xFF5C3B2C, 0xFFCB6758, 0xFFBC7535,
    0xFFD46552, 0xFFB14A37, 0xFF8A1A0E,
};
// Eyes (0x81634894).
constexpr uint32_t kRandomEyes[] = {
    0xFF92B2CA, 0xFF88B049, 0xFFAE9843, 0xFF6381A7, 0xFF727F35,
    0xFF82501D, 0xFF2A72A4, 0xFF37512A, 0xFF5B351E, 0xFF917A51,
    0xFFCECECC, 0xFF312114, 0xFF595D5C, 0xFF212121, 0xFF243F53,
};
// Eye shadow (0x81634988).
constexpr uint32_t kRandomEyeShadow[] = {
    0xFFBA72B6, 0xFFF75A87, 0xFF9A2F7D, 0xFFC5496D, 0xFF631A46, 0xFFAAA6C9,
    0xFF776DD3, 0xFF6E50A4, 0xFFA9CEF0, 0xFF5395CA, 0xFF195381, 0xFFB2B05D,
    0xFFC1C335, 0xFF61701F, 0xFFFFE2A3, 0xFFFEC854, 0xFFE06E32, 0xFFF3BC7B,
    0xFFC08950, 0xFF904F33, 0xFFC1A590, 0xFFB37D59, 0xFF6A3919, 0xFFFFFFFF,
    0xFFA2A89B, 0xFF000000,
};
// Face paint (0x816348D0).
constexpr uint32_t kRandomFacePaint[] = {
    0xFFE8C84F, 0xFFE18417, 0xFFD13927, 0xFFE673B8, 0xFF7F3979, 0xFF5F4294,
    0xFF66BCDC, 0xFF2AB0AB, 0xFF4265BC, 0xFF8ABF55, 0xFF399251, 0xFF4D5523,
    0xFFBCAE89, 0xFF8C603A, 0xFF654428, 0xFFFFFFFF, 0xFF8B8B8B, 0xFF616161,
    0xFFAA7C65, 0xFFAD5F47, 0xFF59332F, 0xFFD75F47, 0xFFAA1D26, 0xFF81271F,
    0xFFECB6BE, 0xFFCF5969, 0xFFB24F7D,
};
// Hair for a group of skin colors (0x816346F4).
constexpr uint32_t kRandomHair1[] = {
    0xFF6E5326, 0xFF745131, 0xFF553921, 0xFF372116, 0xFF493421, 0xFF1F120B,
    0xFF0D0D0D, 0xFF92340E, 0xFF682618, 0xFF523436, 0xFF4F463D,
};
// Hair for a group of skin colors (0x81634720).
constexpr uint32_t kRandomHair2[] = {
    0xFFDECFBA, 0xFFDCB74F, 0xFFBFA783, 0xFFBD934B, 0xFF988054, 0xFF906636,
    0xFF85541A, 0xFF6E5326, 0xFF745131, 0xFF553921, 0xFF372116, 0xFF493421,
    0xFF1F120B, 0xFF0D0D0D, 0xFFE3802F, 0xFF92340E, 0xFFB85E22, 0xFF682618,
    0xFF8E8274, 0xFF753E1F, 0xFF523436, 0xFF4F463D,
};
// Hair for a group of skin colors (0x816347BC).
constexpr uint32_t kRandomHair3[] = {
    0xFF553921, 0xFF372116, 0xFF493421, 0xFF1F120B, 0xFF0D0D0D,
    0xFF92340E, 0xFF682618, 0xFF523436, 0xFF4F463D,
};
// Hair for a group of skin colors (0x81634778).
constexpr uint32_t kRandomHair4[] = {
    0xFFDCB74F, 0xFFBD934B, 0xFF906636, 0xFF85541A, 0xFF6E5326, 0xFF745131,
    0xFF553921, 0xFF372116, 0xFF493421, 0xFF1F120B, 0xFF0D0D0D, 0xFF92340E,
    0xFFB85E22, 0xFF682618, 0xFF753E1F, 0xFF523436, 0xFF4F463D,
};
// Hair for a group of skin colors (0x816347E0).
constexpr uint32_t kRandomHair5[] = {
    0xFFE4D381, 0xFFFEEF7C, 0xFFDCB74F, 0xFFBFA783, 0xFFF7D748, 0xFFBD934B,
    0xFF988054, 0xFF906636, 0xFF85541A, 0xFF6E5326, 0xFF745131, 0xFF553921,
    0xFF372116, 0xFF493421, 0xFF1F120B, 0xFF0D0D0D, 0xFFE3802F, 0xFF92340E,
    0xFFB85E22, 0xFF682618, 0xFF8E8274, 0xFF753E1F, 0xFF523436, 0xFF4F463D,
};
// Hair for a group of skin colors (0x81634840).
constexpr uint32_t kRandomHair6[] = {
    0xFFE4D381, 0xFFDCB74F, 0xFFBD934B, 0xFF988054, 0xFF906636, 0xFF85541A,
    0xFF6E5326, 0xFF745131, 0xFF553921, 0xFF372116, 0xFF493421, 0xFF1F120B,
    0xFF0D0D0D, 0xFFE3802F, 0xFF92340E, 0xFFB85E22, 0xFF682618, 0xFF8E8274,
    0xFF753E1F, 0xFF523436, 0xFF4F463D,
};
// The hair colors that go with each skin color above (0x81981448).
constexpr std::span<const uint32_t> kRandomHairForSkin[] = {
    kRandomHair1, kRandomHair3, kRandomHair2, kRandomHair4,
    kRandomHair5, kRandomHair6, kRandomHair5, kRandomHair6,
    kRandomHair2, kRandomHair4, kRandomHair1, kRandomHair1,
};
static_assert(std::size(kRandomHairForSkin) == std::size(kRandomSkin));
}  // namespace

bool RandomizeAvatar(uint64_t seed, uint32_t body_type,
                     AvatarDescription* avatar) {
  const AvatarAssetPack* pack = AvatarAssetPack::Get();
  if (!pack) {
    return false;
  }
  std::mt19937_64 random(seed);
  *avatar = AvatarDescription();
  const uint8_t gender = body_type == 1 || body_type == 2
                             ? uint8_t(body_type)
                             : uint8_t(1 + random() % 2);
  avatar->gender = gender;
  avatar->weight = kRandomBodySteps[random() % std::size(kRandomBodySteps)];
  avatar->height = kRandomBodySteps[random() % std::size(kRandomBodySteps)];
  const auto& records = pack->records();
  // One of the editor's items of a kind, made and styled for the body;
  // UINT32_MAX for none. xam's list (0x8197EF08) has only items that take a
  // single slot, so no dresses, suits or gloves, and no hat variants of the
  // hair. xam spreads the items evenly over the avatars asked for at once
  // (0x8197FA98) and gives clothes one of their color sets; here each is
  // picked on its own, in its first colors.
  auto pick = [&](const RandomPartChance& kind) {
    if (random() % 100 >= (gender == 1 ? kind.male : kind.female)) {
      return UINT32_MAX;
    }
    std::vector<uint32_t> items;
    for (uint32_t i = 0; i < records.size(); ++i) {
      const AvatarAssetPack::Record& r = records[i];
      if (r.strb_offset && r.type >= 1 && r.type <= 3 && (r.flags & 3) == 1 &&
          (r.gender & gender) && (!r.style || (r.style & gender)) &&
          r.slots == kind.slot) {
        items.push_back(i);
      }
    }
    return items.empty() ? UINT32_MAX : items[random() % items.size()];
  };
  for (const RandomPartChance& kind : kRandomFeatures) {
    const uint32_t index = pick(kind);
    if (index != UINT32_MAX) {
      avatar->items.push_back(index);
    }
  }
  std::vector<uint32_t> clothes;
  for (const RandomPartChance& kind : kRandomWearables) {
    const uint32_t index = pick(kind);
    if (index == UINT32_MAX) {
      continue;
    }
    // Hair, top, trousers and shoes go last: the manifest repeats its last
    // four clothes as the ones to go back to.
    if (kind.slot & 0x3C) {
      clothes.push_back(index);
    } else {
      avatar->items.push_back(index);
    }
  }
  avatar->items.insert(avatar->items.end(), clothes.begin(), clothes.end());
  // The hair color goes with the skin; eyebrows and facial hair have it too.
  auto color = [&random](std::span<const uint32_t> colors) {
    return colors[random() % colors.size()];
  };
  const size_t skin = random() % std::size(kRandomSkin);
  const uint32_t hair = color(kRandomHairForSkin[skin]);
  const uint32_t paint = color(kRandomFacePaint);
  avatar->colors = {kRandomSkin[skin],
                    hair,
                    color(kRandomLips),
                    color(kRandomEyes),
                    hair,
                    color(kRandomEyeShadow),
                    hair,
                    paint,
                    paint};
  return true;
}

bool DecodeAvatarTexture(const AvatarAssets& assets,
                         const std::array<uint32_t, 11>& texture,
                         uint32_t slice, std::vector<uint32_t>* rgba) {
  const uint32_t format = texture[0];
  const uint32_t width = texture[1];
  const uint32_t height = texture[2];
  const uint32_t block_bytes = TextureBlockBytes(format);
  if (!block_bytes || !width || !height || width > 4096 || height > 4096 ||
      slice >= std::max<uint32_t>(texture[8], 1)) {
    return false;
  }
  const bool tiled = (format & 0x100) != 0;
  const uint32_t blocks_x = (width + 3) / 4;
  const uint32_t blocks_y = (height + 3) / 4;
  const uint32_t pitch = xe::align<uint32_t>(blocks_x, 32);
  const size_t base = size_t(texture[9]) + size_t(slice) * texture[5];
  rgba->assign(size_t(width) * height, 0);
  auto expand565 = [](uint32_t c, uint32_t* rgb) {
    rgb[0] = (c >> 11) * 255 / 31;
    rgb[1] = ((c >> 5) & 63) * 255 / 63;
    rgb[2] = (c & 31) * 255 / 31;
  };
  for (uint32_t by = 0; by < blocks_y; ++by) {
    for (uint32_t bx = 0; bx < blocks_x; ++bx) {
      const size_t offset =
          base +
          (tiled
               ? size_t(TiledOffset2D(bx, by, pitch, block_bytes == 8 ? 3 : 4))
               : (size_t(by) * pitch + bx) * block_bytes);
      if (offset + block_bytes > assets.gpu_data.size()) {
        continue;
      }
      // 8-in-16 endianness.
      uint8_t block[16];
      for (uint32_t i = 0; i < block_bytes; i += 2) {
        block[i] = assets.gpu_data[offset + i + 1];
        block[i + 1] = assets.gpu_data[offset + i];
      }
      const uint8_t* color = block_bytes == 16 ? block + 8 : block;
      const uint32_t c0 = color[0] | color[1] << 8;
      const uint32_t c1 = color[2] | color[3] << 8;
      const uint32_t indices = LoadLE32(color + 4);
      uint32_t palette[4][3];
      expand565(c0, palette[0]);
      expand565(c1, palette[1]);
      const bool four = c0 > c1 || block_bytes == 16;
      for (uint32_t k = 0; k < 3; ++k) {
        palette[2][k] = four ? (2 * palette[0][k] + palette[1][k]) / 3
                             : (palette[0][k] + palette[1][k]) / 2;
        palette[3][k] = four ? (palette[0][k] + 2 * palette[1][k]) / 3 : 0;
      }
      uint32_t alphas[16];
      if ((format & 0x3F) == 0x14) {
        // DXT5: interpolated alpha.
        const uint32_t a0 = block[0], a1 = block[1];
        uint32_t alpha_palette[8] = {a0, a1};
        for (uint32_t k = 0; k < 6; ++k) {
          alpha_palette[2 + k] =
              a0 > a1 ? ((6 - k) * a0 + (k + 1) * a1) / 7
                      : (k < 4 ? ((4 - k) * a0 + (k + 1) * a1) / 5
                               : (k == 4 ? 0 : 255));
        }
        uint64_t bits = 0;
        for (uint32_t k = 0; k < 6; ++k) {
          bits |= uint64_t(block[2 + k]) << (8 * k);
        }
        for (uint32_t k = 0; k < 16; ++k) {
          alphas[k] = alpha_palette[(bits >> (3 * k)) & 7];
        }
      } else if ((format & 0x3F) == 0x13) {
        // DXT3: explicit alpha.
        for (uint32_t k = 0; k < 16; ++k) {
          alphas[k] = ((block[k / 2] >> (4 * (k & 1))) & 15) * 17;
        }
      } else {
        for (uint32_t k = 0; k < 16; ++k) {
          alphas[k] = (!four && ((indices >> (2 * k)) & 3) == 3) ? 0 : 255;
        }
      }
      for (uint32_t k = 0; k < 16; ++k) {
        const uint32_t x = bx * 4 + (k & 3), y = by * 4 + (k >> 2);
        if (x >= width || y >= height) {
          continue;
        }
        const uint32_t* p = palette[(indices >> (2 * k)) & 3];
        (*rgba)[size_t(y) * width + x] =
            p[0] | p[1] << 8 | p[2] << 16 | alphas[k] << 24;
      }
    }
  }
  return true;
}

bool GenerateAvatarManifest(uint64_t seed, uint32_t body_type,
                            std::span<uint8_t> manifest) {
  AvatarDescription avatar;
  return RandomizeAvatar(seed, body_type, &avatar) &&
         WriteAvatarManifest(avatar, manifest);
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe
