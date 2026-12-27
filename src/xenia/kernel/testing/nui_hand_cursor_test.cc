/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/nui/nui_hand_cursor.h"

#include <algorithm>
#include <cmath>

#include "third_party/catch/include/catch.hpp"

namespace xe {
namespace kernel {
namespace nui {
namespace test {

constexpr float kPicture = 1.0f / 60.0f;

TEST_CASE("hand_cursor_starts_at_the_hand", "[nui]") {
  HandCursor cursor;
  cursor.AddPosition({0.1f, -0.2f}, 0.0f, false);
  const auto shown = cursor.Advance(kPicture);
  REQUIRE(shown.x == Approx(0.1f));
  REQUIRE(shown.y == Approx(-0.2f));
}

TEST_CASE("hand_cursor_reaches_a_hand_that_stops", "[nui]") {
  HandCursor cursor;
  cursor.AddPosition({0.0f, 0.0f}, 0.0f, false);
  float farthest = 0.0f;
  HandCursor::Position shown = {};
  // 20 cm in 0.3 s, at 20 positions a second and 60 pictures a second.
  for (int picture = 0; picture < 90; ++picture) {
    if (picture % 3 == 0) {
      const float moved = std::min(float(picture) * kPicture / 0.3f, 1.0f);
      cursor.AddPosition({0.2f * moved, 0.0f}, 0.05f, false);
    }
    shown = cursor.Advance(kPicture);
    farthest = std::max(farthest, shown.x);
  }
  REQUIRE(shown.x == Approx(0.2f).margin(0.005));
  REQUIRE(farthest < 0.21f);
}

TEST_CASE("hand_cursor_keeps_up_with_a_moving_hand", "[nui]") {
  HandCursor cursor;
  cursor.AddPosition({0.0f, 0.0f}, 0.0f, false);
  constexpr float kSpeed = 0.3f;  // m/s
  float hand = 0.0f;
  float shown = 0.0f;
  // 1 s, at 30 positions a second and 60 pictures a second.
  for (int picture = 1; picture <= 60; ++picture) {
    hand = kSpeed * float(picture) * kPicture;
    if (picture % 2 == 0) {
      cursor.AddPosition({hand, 0.0f}, 2.0f * kPicture, false);
    }
    shown = cursor.Advance(kPicture).x;
  }
  REQUIRE(shown < hand);
  REQUIRE((hand - shown) / kSpeed < 0.1f);
}

TEST_CASE("hand_cursor_glides_and_holds_a_shaking_hand", "[nui]") {
  HandCursor cursor;
  cursor.AddPosition({0.0f, 0.0f}, 0.0f, false);
  float reach = 0.0f;
  float step = 0.0f;
  float last = 0.0f;
  // 1 cm to either side, turn about.
  for (int picture = 0; picture < 300; ++picture) {
    if (picture % 3 == 0) {
      cursor.AddPosition({picture % 2 ? 0.01f : -0.01f, 0.0f}, 0.05f, false);
    }
    const float x = cursor.Advance(kPicture).x;
    if (picture > 60) {
      reach = std::max(reach, std::abs(x));
      step = std::max(step, std::abs(x - last));
    }
    last = x;
  }
  REQUIRE(reach < 0.005f);
  REQUIRE(step < 0.002f);
}

}  // namespace test
}  // namespace nui
}  // namespace kernel
}  // namespace xe
