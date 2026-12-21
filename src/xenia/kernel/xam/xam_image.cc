/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include <cstdint>
#include <cstring>
#include <vector>

#include "xenia/base/logging.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/util/shim_utils.h"
#include "xenia/kernel/xam/xam_private.h"
#include "xenia/xbox.h"

// stb_image is already linked once into xenia-ui; this copy stays private to
// this file so the kernel needs nothing from the UI library.
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include "third_party/stb/stb_image.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace xe {
namespace kernel {
namespace xam {

// XamPngDecode, as xam 17559 does it.
//
// The export (0x816B11C0) packs its six arguments into a block and sends
// message 0x24002 to xam's own app (0xFE, handler 0x816BD930, which hands the
// 0x24xxx messages to 0x816B10A8). The decoder (0x816B0D98) is libpng:
//  - png_sig_cmp over the given size, then png_read_info and png_get_IHDR.
//  - tRNS becomes alpha, 16-bit channels drop to 8, palettes and gray below
//    8 bits expand, gray becomes RGB, alpha moves first (png_set_swap_alpha)
//    and a picture without alpha gets 0xFF in front (png_set_filler, before).
//    Each pixel comes out as the bytes A, R, G, B, rows of width * 4 bytes.
//  - Wider or taller than 2048: E_FAIL. Output smaller than width * height *
//    4: E_OUTOFMEMORY, nothing written. Any libpng error: E_FAIL. Nothing
//    tells the caller the size; titles know it from the picture they ship.
//  - With a texture header in the fifth argument, xam instead sets that
//    header up as a linear A8R8G8B8 texture at the output and writes rows at
//    its pitch (and with a sixth argument wraps it in an object of its UI).
//    That is not done here: such a call fails as a bad picture would.
// The app answers at once: with an overlapped it is completed with
// ERROR_FUNCTION_FAILED or 0, the decoder's HRESULT as the extended error and
// a length of 0 (0x816A2588), and the call returns
// HRESULT_FROM_WIN32(ERROR_IO_PENDING) (0x816A3128); without one the call
// returns the decoder's HRESULT.
namespace {

constexpr uint32_t kPngMaxDimension = 2048;
// E_OUTOFMEMORY, what xam answers for an output too small for the picture.
constexpr X_HRESULT kPngOutputTooSmall = 0x8007000E;

uint32_t ReadBE32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
         (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

uint32_t PngCrc(const uint8_t* data, size_t size) {
  struct Table {
    uint32_t entries[256];
    Table() {
      for (uint32_t n = 0; n < 256; ++n) {
        uint32_t c = n;
        for (int k = 0; k < 8; ++k) {
          c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
        entries[n] = c;
      }
    }
  };
  static const Table crc_table;
  const uint32_t* table = crc_table.entries;
  uint32_t c = 0xFFFFFFFFu;
  for (size_t i = 0; i < size; ++i) {
    c = table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
  }
  return c ^ 0xFFFFFFFFu;
}

// Builds the part of the file libpng reads: everything up to the end of the
// first run of IDAT chunks, then IEND. Like libpng, a critical chunk with a
// bad CRC fails (the last IDAT's is not checked, png_read_end is never
// called) and an ancillary one is dropped. Returns false on a bad file.
bool PreparePng(const uint8_t* data, size_t size, std::vector<uint8_t>* out,
                uint32_t* width, uint32_t* height, bool* interlaced) {
  static const uint8_t kSignature[8] = {0x89, 'P',  'N',  'G',
                                        0x0D, 0x0A, 0x1A, 0x0A};
  // png_sig_cmp compares only as many bytes as it is given; a short file
  // then fails on its first read.
  if (size < 8 || std::memcmp(data, kSignature, 8) != 0) {
    return false;
  }
  out->assign(data, data + 8);
  size_t pos = 8;
  bool seen_ihdr = false;
  bool in_idat = false;
  while (true) {
    if (size - pos < 12) {
      if (in_idat) {
        break;
      }
      return false;
    }
    const uint32_t length = ReadBE32(data + pos);
    const uint8_t* type = data + pos + 4;
    if (length > 0x7FFFFFFFu || size - pos - 12 < length) {
      return false;
    }
    const bool is_idat = std::memcmp(type, "IDAT", 4) == 0;
    if (in_idat && !is_idat) {
      break;
    }
    const size_t chunk_size = size_t(length) + 12;
    const bool critical = (type[0] & 0x20) == 0;
    const bool crc_ok =
        PngCrc(type, size_t(length) + 4) == ReadBE32(type + 4 + length);
    if (!seen_ihdr) {
      if (std::memcmp(type, "IHDR", 4) != 0 || length != 13 || !crc_ok) {
        return false;
      }
      seen_ihdr = true;
      *width = ReadBE32(type + 4);
      *height = ReadBE32(type + 8);
      *interlaced = type[4 + 12] != 0;
    } else if (is_idat) {
      in_idat = true;
      // The last IDAT's CRC is only read by png_read_end.
      const size_t next = pos + chunk_size;
      const bool last =
          size - next < 8 || std::memcmp(data + next + 4, "IDAT", 4) != 0;
      if (!crc_ok && !last) {
        return false;
      }
    } else if (std::memcmp(type, "IEND", 4) == 0) {
      // IEND before any image data.
      return false;
    } else if (!crc_ok) {
      if (critical) {
        return false;
      }
      pos += chunk_size;
      continue;
    }
    out->insert(out->end(), data + pos, data + pos + chunk_size);
    pos += chunk_size;
    if (in_idat && pos == size) {
      break;
    }
  }
  static const uint8_t kIend[12] = {0,   0,   0,    0,    'I',  'E',
                                    'N', 'D', 0xAE, 0x42, 0x60, 0x82};
  out->insert(out->end(), kIend, kIend + sizeof(kIend));
  return true;
}

X_HRESULT DecodePng(uint32_t png_ptr, uint32_t png_size, uint32_t output_ptr,
                    uint32_t output_size, uint32_t texture_ptr) {
  auto memory = kernel_state()->memory();
  if (!png_ptr || !png_size) {
    return X_E_FAIL;
  }
  if (texture_ptr) {
    XELOGW("XamPngDecode: decoding into a texture header is not done");
    return X_E_FAIL;
  }
  const uint8_t* png = memory->TranslateVirtual<const uint8_t*>(png_ptr);
  std::vector<uint8_t> file;
  uint32_t width = 0, height = 0;
  bool interlaced = false;
  if (!PreparePng(png, png_size, &file, &width, &height, &interlaced)) {
    return X_E_FAIL;
  }
  if (width == 0 || height == 0 || width > kPngMaxDimension ||
      height > kPngMaxDimension) {
    return X_E_FAIL;
  }
  if (uint64_t(width) * 4 * height > output_size) {
    return kPngOutputTooSmall;
  }
  // xam's libpng reads an interlaced picture row by row without
  // png_set_interlace_handling, so it gets the passes one after another
  // rather than the picture. Not reproduced: fail as a bad picture.
  if (interlaced) {
    XELOGW("XamPngDecode: interlaced picture, not decoded");
    return X_E_FAIL;
  }
  int w = 0, h = 0, channels = 0;
  stbi_uc* pixels = stbi_load_from_memory(file.data(), int(file.size()), &w, &h,
                                          &channels, 4);
  if (!pixels) {
    return X_E_FAIL;
  }
  if (uint32_t(w) != width || uint32_t(h) != height) {
    stbi_image_free(pixels);
    return X_E_FAIL;
  }
  uint8_t* out = memory->TranslateVirtual<uint8_t*>(output_ptr);
  const size_t count = size_t(width) * height;
  for (size_t i = 0; i < count; ++i) {
    out[i * 4 + 0] = pixels[i * 4 + 3];
    out[i * 4 + 1] = pixels[i * 4 + 0];
    out[i * 4 + 2] = pixels[i * 4 + 1];
    out[i * 4 + 3] = pixels[i * 4 + 2];
  }
  stbi_image_free(pixels);
  return X_E_SUCCESS;
}

}  // namespace

dword_result_t XamPngDecode_entry(lpvoid_t png_ptr, dword_t png_size,
                                  lpvoid_t output_ptr, dword_t output_size,
                                  lpvoid_t texture_ptr, lpvoid_t object_ptr,
                                  pointer_t<XAM_OVERLAPPED> overlapped_ptr) {
  const X_HRESULT result =
      DecodePng(png_ptr.guest_address(), png_size, output_ptr.guest_address(),
                output_size, texture_ptr.guest_address());
  if (overlapped_ptr) {
    kernel_state()->CompleteOverlappedImmediateEx(
        overlapped_ptr,
        int32_t(result) < 0 ? X_ERROR_FUNCTION_FAILED : X_ERROR_SUCCESS, result,
        0);
    return X_HRESULT_FROM_WIN32(X_ERROR_IO_PENDING);
  }
  return result;
}
DECLARE_XAM_EXPORT1(XamPngDecode, kNone, kImplemented);

}  // namespace xam
}  // namespace kernel
}  // namespace xe

DECLARE_XAM_EMPTY_REGISTER_EXPORTS(Image);
