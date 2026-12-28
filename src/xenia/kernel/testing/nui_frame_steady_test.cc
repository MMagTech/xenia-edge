/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/nui/nui_frame_steady.h"

#include <cmath>
#include <cstring>
#include <vector>

#include "third_party/catch/include/catch.hpp"

namespace xe {
namespace kernel {
namespace nui {
namespace test {

constexpr uint32_t kElbow = 9, kWrist = 10, kHand = 11, kHandLeft = 7;
constexpr double kBody = 1.0 / 30.0;

// A frame with one player, whose joints are all at one place at first.
struct Frame {
  std::vector<uint8_t> bytes = std::vector<uint8_t>(0x30 + 6 * 0x1C0);
  uint8_t* skeleton;

  explicit Frame(int slot = 0, uint32_t tracking_id = 1) {
    skeleton = bytes.data() + 0x30 + slot * 0x1C0;
    xe::store_and_swap<uint32_t>(skeleton, 2);
    xe::store_and_swap<uint32_t>(skeleton + 4, tracking_id);
    for (uint32_t joint = 0; joint < 20; ++joint) {
      Set(joint, 0.0f, 0.0f, 2.5f);
      SetState(joint, 2);
    }
  }
  void Set(uint32_t joint, float x, float y, float z) {
    uint8_t* position = skeleton + 0x20 + joint * 0x10;
    xe::store_and_swap<float>(position, x);
    xe::store_and_swap<float>(position + 4, y);
    xe::store_and_swap<float>(position + 8, z);
  }
  void SetState(uint32_t joint, uint32_t state) {
    xe::store_and_swap<uint32_t>(skeleton + 0x160 + joint * 4, state);
  }
  float X(uint32_t joint) const {
    return xe::load_and_swap<float>(skeleton + 0x20 + joint * 0x10);
  }
  uint32_t State(uint32_t joint) const {
    return xe::load_and_swap<uint32_t>(skeleton + 0x160 + joint * 4);
  }
};

// What is left of the right hand's way from left to right after each body.
static std::vector<float> Shown(const std::vector<float>& way,
                                double seconds = kBody) {
  FrameSteady steady;
  std::vector<float> shown;
  double time = 1.0;
  for (const float x : way) {
    Frame frame;
    frame.Set(kHand, x, 0.0f, 2.0f);
    steady.Steady(frame.bytes.data(), time);
    shown.push_back(frame.X(kHand));
    time += seconds;
  }
  return shown;
}

TEST_CASE("frame_steady_takes_out_a_throw", "[nui]") {
  REQUIRE(Shown({0.0f, 0.01f, 0.01f, 0.13f, 0.02f, 0.01f}) ==
          std::vector<float>{0.0f, 0.01f, 0.01f, 0.01f, 0.02f, 0.01f});
}

TEST_CASE("frame_steady_lets_a_move_through_after_one_body", "[nui]") {
  REQUIRE(Shown({0.0f, 0.0f, 0.12f, 0.12f, 0.13f}) ==
          std::vector<float>{0.0f, 0.0f, 0.0f, 0.12f, 0.13f});
  // Or if the next body has it farther on.
  REQUIRE(Shown({0.0f, 0.0f, 0.12f, 0.24f, 0.36f}) ==
          std::vector<float>{0.0f, 0.0f, 0.0f, 0.24f, 0.36f});
}

TEST_CASE("frame_steady_leaves_waves_and_swipes_alone", "[nui]") {
  constexpr float kPi = 3.14159265f;
  // 30 cm from side to side, twice a second: 1.9 m/s in the middle.
  std::vector<float> wave;
  for (int i = 0; i < 90; ++i) {
    wave.push_back(0.15f * std::sin(2.0f * kPi * 2.0f * float(i) / 30.0f));
  }
  // It starts at full speed, which an arm doesn't.
  wave.erase(wave.begin(), wave.begin() + 4);
  REQUIRE(Shown(wave) == wave);
  // 50 cm in 0.33 s, the way an arm does it: 2.8 m/s in the middle.
  std::vector<float> swipe(5, 0.0f);
  for (int i = 1; i <= 10; ++i) {
    const float t = float(i) / 10.0f;
    swipe.push_back(0.5f * t * t * t * (10.0f - 15.0f * t + 6.0f * t * t));
  }
  swipe.insert(swipe.end(), 5, 0.5f);
  REQUIRE(Shown(swipe) == swipe);
}

TEST_CASE("frame_steady_leaves_a_jerky_wave_alone", "[nui]") {
  // As people wave: 12 cm from one body to the next, and a rest at each end.
  std::vector<float> wave(20, 0.0f);
  for (int i = 0; i < 4; ++i) {
    for (const float x : {0.09f, 0.21f, 0.28f, 0.3f, 0.3f, 0.3f, 0.2f, 0.08f,
                          0.01f, 0.0f, 0.0f, 0.0f}) {
      wave.push_back(x);
    }
  }
  const std::vector<float> shown = Shown(wave);
  // From a hand that was still, the first body may be a throw.
  REQUIRE(shown[20] == 0.0f);
  wave[20] = 0.0f;
  REQUIRE(shown == wave);
}

TEST_CASE("frame_steady_puts_the_forearm_back_with_the_hand", "[nui]") {
  FrameSteady steady;
  Frame before;
  before.Set(kElbow, 0.3f, 0.0f, 2.4f);
  before.Set(kWrist, 0.2f, 0.0f, 2.1f);
  before.Set(kHand, 0.1f, 0.0f, 2.0f);
  REQUIRE(steady.Steady(before.bytes.data(), 1.0) == 0);
  Frame thrown;
  thrown.Set(kElbow, 0.4f, 0.0f, 2.4f);
  thrown.Set(kWrist, 0.4f, 0.0f, 2.1f);
  thrown.Set(kHand, 0.4f, 0.0f, 2.0f);
  thrown.SetState(kHand, 1);
  thrown.Set(kHandLeft, 0.02f, 0.0f, 2.5f);
  REQUIRE(steady.Steady(thrown.bytes.data(), 1.0 + kBody) == 1);
  REQUIRE(thrown.X(kElbow) == 0.3f);
  REQUIRE(thrown.X(kWrist) == 0.2f);
  REQUIRE(thrown.X(kHand) == 0.1f);
  // Nothing else: not the state, and not the other hand.
  REQUIRE(thrown.State(kHand) == 1);
  REQUIRE(thrown.X(kHandLeft) == 0.02f);
}

TEST_CASE("frame_steady_starts_over", "[nui]") {
  FrameSteady steady;
  double time = 1.0;
  const auto shown = [&](Frame frame, float x) {
    frame.Set(kHand, x, 0.0f, 2.0f);
    steady.Steady(frame.bytes.data(), time);
    time += kBody;
    return frame.X(kHand);
  };
  shown(Frame(0, 1), 0.0f);
  // With another player.
  REQUIRE(shown(Frame(0, 2), 0.5f) == 0.5f);
  // After a body in which nobody was there.
  Frame nobody;
  xe::store_and_swap<uint32_t>(nobody.skeleton, 0);
  shown(nobody, 0.5f);
  REQUIRE(shown(Frame(0, 2), 0.0f) == 0.0f);
  // After the hand was lost.
  Frame lost(0, 2);
  lost.SetState(kHand, 0);
  REQUIRE(shown(lost, 0.7f) == 0.7f);
  REQUIRE(shown(Frame(0, 2), 0.3f) == 0.3f);
  // And after a while without bodies.
  time += 1.0;
  REQUIRE(shown(Frame(0, 2), 0.8f) == 0.8f);
}

TEST_CASE("frame_steady_keeps_two_players_apart", "[nui]") {
  FrameSteady steady;
  for (int i = 0; i < 4; ++i) {
    Frame frame(1, 7);
    std::memcpy(frame.bytes.data() + 0x30 + 4 * 0x1C0, frame.skeleton, 0x1C0);
    frame.Set(kHand, i == 2 ? 0.3f : 0.0f, 0.0f, 2.0f);
    frame.skeleton = frame.bytes.data() + 0x30 + 4 * 0x1C0;
    xe::store_and_swap<uint32_t>(frame.skeleton + 4, 8);
    frame.Set(kHand, 0.5f, 0.0f, 2.0f);
    REQUIRE(steady.Steady(frame.bytes.data(), 1.0 + i * kBody) ==
            (i == 2 ? 1 : 0));
    REQUIRE(frame.X(kHand) == 0.5f);
  }
}

}  // namespace test
}  // namespace nui
}  // namespace kernel
}  // namespace xe
