/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/nui/nui_hud.h"

#include <vector>

#include "third_party/catch/include/catch.hpp"
#include "xenia/base/memory.h"

namespace xe {
namespace kernel {
namespace nui {
namespace test {

// Message 0x2B002 with players standing side by side, the right hand of each
// held out in the middle of the cursor's range, or as far beside it as given.
struct Message {
  std::vector<uint8_t> data = std::vector<uint8_t>(0xAE0);

  void AddPlayer(int slot, uint32_t tracking_id, float hand_x) {
    uint8_t* skeleton = data.data() + 48 + slot * 448;
    xe::store_and_swap<uint32_t>(skeleton, 2);
    xe::store_and_swap<uint32_t>(skeleton + 4, tracking_id);
    const float x = float(slot);
    SetJoint(skeleton, 2, x, 0.4f, 2.0f);           // shoulder center
    SetJoint(skeleton, 3, x, 0.6f, 2.0f);           // head
    SetJoint(skeleton, 4, x - 0.18f, 0.3f, 2.0f);   // left shoulder
    SetJoint(skeleton, 7, x - 0.25f, -0.3f, 1.9f);  // left hand
    SetJoint(skeleton, 8, x + 0.18f, 0.3f, 2.0f);   // right shoulder
    // The middle is 12 cm outside the right shoulder.
    SetJoint(skeleton, 11, x + 0.3f + hand_x, 0.25f, 1.6f);
  }
  static void SetJoint(uint8_t* skeleton, int joint, float x, float y,
                       float z) {
    uint8_t* position = skeleton + 32 + joint * 16;
    xe::store_and_swap<float>(position, x);
    xe::store_and_swap<float>(position + 4, y);
    xe::store_and_swap<float>(position + 8, z);
    xe::store_and_swap<uint32_t>(skeleton + 352 + joint * 4, 2);
  }
};

TEST_CASE("hud_cursor_waits_for_its_player", "[nui]") {
  Message both, second;
  both.AddPlayer(0, 11, -0.1f);
  both.AddPlayer(1, 12, 0.1f);
  second.AddPlayer(1, 12, 0.1f);

  NuiHud hud;
  float x = 0.0f, y = 0.0f;
  REQUIRE(!hud.GetHandCursor(0, x, y));
  hud.OnSkeletonFrame(both.data.data(), 0);
  REQUIRE(hud.GetHandCursor(0, x, y));
  REQUIRE(hud.cursor_tracking_id() == 11);
  REQUIRE(x == Approx(0.3f).margin(0.001));
  REQUIRE(y == Approx(0.5f).margin(0.001));

  // Not for a frame or two without them.
  for (int i = 0; i < 2; ++i) {
    hud.OnSkeletonFrame(second.data.data(), 0);
    REQUIRE(hud.GetHandCursor(0, x, y));
    REQUIRE(hud.cursor_tracking_id() == 11);
    REQUIRE(x == Approx(0.3f).margin(0.001));
  }
  hud.OnSkeletonFrame(both.data.data(), 0);
  REQUIRE(hud.GetHandCursor(0, x, y));
  REQUIRE(hud.cursor_tracking_id() == 11);

  // The other player's once they are gone.
  for (int i = 0; i < 5; ++i) {
    hud.OnSkeletonFrame(second.data.data(), 0);
    REQUIRE(hud.GetHandCursor(0, x, y));
  }
  REQUIRE(hud.cursor_tracking_id() == 12);
}

TEST_CASE("hud_cursor_starts_at_the_hand_of_another_player", "[nui]") {
  Message both;
  both.AddPlayer(0, 11, -0.1f);
  both.AddPlayer(1, 12, 0.1f);

  NuiHud hud;
  float x = 0.0f, y = 0.0f;
  hud.OnSkeletonFrame(both.data.data(), 0);
  REQUIRE(hud.GetHandCursor(11, x, y));
  REQUIRE(x == Approx(0.3f).margin(0.001));
  REQUIRE(hud.GetHandCursor(12, x, y));
  REQUIRE(hud.cursor_tracking_id() == 12);
  REQUIRE(x == Approx(0.7f).margin(0.001));
}

}  // namespace test
}  // namespace nui
}  // namespace kernel
}  // namespace xe
