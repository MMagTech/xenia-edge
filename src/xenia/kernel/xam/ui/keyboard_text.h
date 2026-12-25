/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_UI_KEYBOARD_TEXT_H_
#define XENIA_KERNEL_XAM_UI_KEYBOARD_TEXT_H_

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <string>
#include <string_view>

#include "third_party/utfcpp/source/utf8.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

// The line of text on the on-screen keyboard: whole characters, a cursor
// between two of them, and a limit in UTF-16 code units, which is how a title
// counts the room in its buffer.
class KeyboardText {
 public:
  explicit KeyboardText(size_t max_units) : max_units_(max_units) {}

  // As much of the UTF-8 text as fits, with the cursor at its end.
  void Set(std::string_view text) {
    Clear();
    Insert(text);
  }

  // Marks all of the text, for what is typed next to take its place. Moving
  // the cursor keeps it.
  void Highlight() { highlighted_ = !characters_.empty(); }
  bool highlighted() const { return highlighted_; }

  // At the cursor. False when it doesn't fit.
  bool Insert(char32_t character) {
    if (highlighted_) {
      Clear();
    }
    if (units() + Units(character) > max_units_) {
      return false;
    }
    characters_.insert(cursor_++, 1, character);
    return true;
  }
  // As much of the UTF-8 text as fits.
  void Insert(std::string_view text) {
    for (char32_t character : Decode(text)) {
      if (!Insert(character)) {
        return;
      }
    }
  }

  void Backspace() {
    if (highlighted_) {
      Clear();
    } else if (cursor_) {
      characters_.erase(--cursor_, 1);
    }
  }
  void Delete() {
    if (highlighted_) {
      Clear();
    } else if (cursor_ < characters_.size()) {
      characters_.erase(cursor_, 1);
    }
  }

  void MoveLeft() { MoveTo(cursor_ ? cursor_ - 1 : 0); }
  void MoveRight() { MoveTo(cursor_ + 1); }
  void MoveToStart() { MoveTo(0); }
  void MoveToEnd() { MoveTo(characters_.size()); }

  std::string text() const { return Encode(characters_); }
  std::string text_before_cursor() const {
    return Encode(std::u32string_view(characters_).substr(0, cursor_));
  }
  size_t length() const { return characters_.size(); }
  // In characters.
  size_t cursor() const { return cursor_; }
  // UTF-16 code units.
  size_t units() const {
    size_t units = 0;
    for (char32_t character : characters_) {
      units += Units(character);
    }
    return units;
  }
  size_t max_units() const { return max_units_; }

  static std::u32string Decode(std::string_view text) {
    std::string valid;
    ::utf8::replace_invalid(text.begin(), text.end(),
                            std::back_inserter(valid));
    std::u32string characters;
    ::utf8::utf8to32(valid.begin(), valid.end(),
                     std::back_inserter(characters));
    return characters;
  }
  static std::string Encode(std::u32string_view characters) {
    std::string text;
    ::utf8::utf32to8(characters.begin(), characters.end(),
                     std::back_inserter(text));
    return text;
  }

 private:
  static size_t Units(char32_t character) { return character > 0xFFFF ? 2 : 1; }

  void Clear() {
    characters_.clear();
    cursor_ = 0;
    highlighted_ = false;
  }
  void MoveTo(size_t cursor) {
    cursor_ = std::min(cursor, characters_.size());
    highlighted_ = false;
  }

  size_t max_units_;
  std::u32string characters_;
  // Characters before it.
  size_t cursor_ = 0;
  bool highlighted_ = false;
};

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_UI_KEYBOARD_TEXT_H_
