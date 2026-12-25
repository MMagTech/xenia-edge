/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/ui/keyboard_text.h"

#include "third_party/catch/include/catch.hpp"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {
namespace test {

TEST_CASE("keyboard_text_types_at_the_cursor", "[keyboard]") {
  KeyboardText text(15);
  text.Set("Plaer");
  text.MoveLeft();
  text.MoveLeft();
  REQUIRE(text.Insert(U'y'));
  REQUIRE(text.text() == "Player");
  REQUIRE(text.text_before_cursor() == "Play");
  text.MoveToEnd();
  text.Insert(" 1");
  REQUIRE(text.text() == "Player 1");
}

TEST_CASE("keyboard_text_erases_both_ways", "[keyboard]") {
  KeyboardText text(15);
  text.Set("abcd");
  text.Backspace();
  REQUIRE(text.text() == "abc");
  text.MoveToStart();
  text.Backspace();
  REQUIRE(text.text() == "abc");
  text.Delete();
  REQUIRE(text.text() == "bc");
  text.MoveToEnd();
  text.Delete();
  REQUIRE(text.text() == "bc");
}

TEST_CASE("keyboard_text_cursor_stays_in_the_text", "[keyboard]") {
  KeyboardText text(15);
  text.MoveLeft();
  text.MoveRight();
  text.Backspace();
  text.Delete();
  REQUIRE(text.text().empty());
  text.Set("ab");
  text.MoveRight();
  REQUIRE(text.text_before_cursor() == "ab");
}

TEST_CASE("keyboard_text_limit_is_in_utf16_units", "[keyboard]") {
  KeyboardText text(4);
  text.Set("abcdef");
  REQUIRE(text.text() == "abcd");
  REQUIRE_FALSE(text.Insert(U'e'));
  text.Backspace();
  // U+1F600 is a surrogate pair, one unit too many here.
  REQUIRE_FALSE(text.Insert(U'\U0001F600'));
  text.Backspace();
  REQUIRE(text.Insert(U'\U0001F600'));
  REQUIRE(text.units() == 4);
  // A character is erased whole.
  text.Backspace();
  REQUIRE(text.text() == "ab");
  text.Set("\xC3\xA9\xC3\xA9");
  REQUIRE(text.units() == 2);

  KeyboardText none(0);
  none.Set("a");
  REQUIRE(none.text().empty());
}

TEST_CASE("keyboard_text_highlighted_is_typed_over", "[keyboard]") {
  KeyboardText text(15);
  text.Set("Player");
  text.Highlight();
  text.Insert(U'a');
  text.Insert(U'b');
  REQUIRE(text.text() == "ab");

  text.Highlight();
  text.Backspace();
  REQUIRE(text.text().empty());
  // Nothing to mark.
  text.Highlight();
  REQUIRE_FALSE(text.highlighted());

  text.Set("Player");
  text.Highlight();
  text.Delete();
  REQUIRE(text.text().empty());
}

TEST_CASE("keyboard_text_highlighted_stays_when_the_cursor_moves",
          "[keyboard]") {
  KeyboardText text(15);
  text.Set("Plaer");
  text.Highlight();
  text.MoveLeft();
  REQUIRE_FALSE(text.highlighted());
  text.MoveLeft();
  text.Insert(U'y');
  REQUIRE(text.text() == "Player");
}

TEST_CASE("keyboard_text_survives_text_that_is_not_utf8", "[keyboard]") {
  KeyboardText text(15);
  text.Set("a\377b");
  REQUIRE(text.text() == "a\357\277\275b");
}

}  // namespace test
}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe
