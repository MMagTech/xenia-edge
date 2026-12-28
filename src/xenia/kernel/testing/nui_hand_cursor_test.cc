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

// A player 2 m away, the right hand held out at x and y from the middle of the
// cursor's range, the left one hanging down.
HandCursor::Body PlayerPointingAt(float x, float y, uint32_t state = 2) {
  HandCursor::Body body = {};
  body.head = {0.0f, 0.6f, 2.0f, 2};
  body.shoulder_center = {0.0f, 0.4f, 2.0f, 2};
  body.shoulder_left = {-0.18f, 0.3f, 2.0f, 2};
  body.shoulder_right = {0.18f, 0.3f, 2.0f, 2};
  body.hand_left = {-0.25f, -0.3f, 1.95f, 2};
  // The middle is 12 cm outside the arm's own shoulder and 15 cm below the
  // shoulders.
  body.hand_right = {0.3f + x, 0.25f + y, 1.6f, state};
  return body;
}

// Two pictures for each body, as a console and its games have it.
struct Screen {
  static constexpr double kPicture = 1.0 / 60.0;
  HandCursor cursor;
  double time = 100.0;
  HandCursor::Position shown = {};
  // Of the pictures since they were last set to 0.
  float path = 0.0f;
  float longest_step = 0.0f;
  float farthest = 0.0f;  // From the middle.

  void Draw(const HandCursor::Body& body) {
    const bool is_first = !cursor.has_position();
    cursor.AddBody(body, time);
    for (int picture = 0; picture < 2; ++picture) {
      const HandCursor::Position last = shown;
      shown = cursor.At(time);
      time += kPicture;
      if (!is_first) {
        const float step = std::hypot(shown.x - last.x, shown.y - last.y);
        path += step;
        longest_step = std::max(longest_step, step);
      }
      farthest = std::max(farthest, std::hypot(shown.x, shown.y));
    }
  }
  void Draw(const HandCursor::Body& body, int bodies) {
    for (int i = 0; i < bodies; ++i) {
      Draw(body);
    }
  }
};

TEST_CASE("hand_cursor_starts_at_the_hand", "[nui]") {
  Screen screen;
  REQUIRE(!screen.cursor.has_position());
  screen.Draw(PlayerPointingAt(0.1f, -0.15f));
  REQUIRE(screen.cursor.has_position());
  REQUIRE(screen.shown.x == Approx(0.1f).margin(0.0001));
  REQUIRE(screen.shown.y == Approx(-0.15f).margin(0.0001));
}

TEST_CASE("hand_cursor_has_its_middle_outside_the_arms_own_shoulder", "[nui]") {
  // Right hand 12 cm outside the right shoulder: the middle. So is the left
  // hand 12 cm outside the left one.
  Screen right;
  HandCursor::Body body = PlayerPointingAt(0.0f, 0.0f);
  right.Draw(body);
  REQUIRE(right.shown.x == Approx(0.0f).margin(0.0001));
  Screen left;
  body.hand_left = {-0.3f, 0.25f, 1.5f, 2};
  left.Draw(body);
  REQUIRE(left.shown.x == Approx(0.0f).margin(0.0001));
}

TEST_CASE("hand_cursor_comes_to_a_hand_that_stops", "[nui]") {
  Screen screen;
  // 20 cm in 0.3 s.
  for (int body = 0; body < 90; ++body) {
    screen.Draw(
        PlayerPointingAt(0.2f * std::min(float(body) / 9.0f, 1.0f), 0.0f));
  }
  REQUIRE(screen.shown.x == Approx(0.2f).margin(0.01));
  REQUIRE(screen.farthest < 0.201f);
}

TEST_CASE("hand_cursor_trails_a_moving_hand_as_a_consoles_does", "[nui]") {
  // At 2 m a step counts by its length against 21 cm, so the cursor is behind
  // by about the root of step times that: 6 cm at 0.5 m/s.
  Screen screen;
  constexpr float kSpeed = 0.5f;  // m/s
  screen.Draw(PlayerPointingAt(-0.25f, 0.0f), 15);
  float hand = -0.25f;
  for (int body = 0; body < 28; ++body) {
    hand += kSpeed / 30.0f;
    screen.Draw(PlayerPointingAt(hand, 0.0f));
  }
  REQUIRE(screen.shown.x < hand);
  REQUIRE(hand - screen.shown.x > 0.03f);
  REQUIRE(hand - screen.shown.x < 0.09f);
}

TEST_CASE("hand_cursor_holds_a_shaking_hand", "[nui]") {
  Screen screen;
  screen.Draw(PlayerPointingAt(0.0f, 0.0f), 15);
  screen.farthest = screen.longest_step = 0.0f;
  // 1 cm to either side, turn about.
  for (int body = 0; body < 100; ++body) {
    screen.Draw(PlayerPointingAt(body % 2 ? 0.01f : -0.01f, 0.0f));
  }
  REQUIRE(screen.farthest < 0.005f);
  REQUIRE(screen.longest_step < 0.002f);
}

TEST_CASE("hand_cursor_takes_little_of_a_throw", "[nui]") {
  // Tracking has a still hand 4 cm off in one body of 15.
  Screen screen;
  screen.Draw(PlayerPointingAt(0.0f, 0.0f), 15);
  screen.farthest = 0.0f;
  for (int body = 0; body < 90; ++body) {
    screen.Draw(body % 15 == 14 ? PlayerPointingAt(0.04f, 0.0f)
                                : PlayerPointingAt(0.0f, 0.0f));
  }
  REQUIRE(screen.farthest < 0.012f);
}

TEST_CASE("hand_cursor_takes_less_of_a_guessed_hand", "[nui]") {
  // The same 5 cm to the side, tracked and guessed.
  Screen tracked, guessed;
  tracked.Draw(PlayerPointingAt(0.0f, 0.0f), 15);
  guessed.Draw(PlayerPointingAt(0.0f, 0.0f), 15);
  tracked.Draw(PlayerPointingAt(0.05f, 0.0f), 6);
  guessed.Draw(PlayerPointingAt(0.05f, 0.0f, 1), 6);
  REQUIRE(tracked.shown.x > 0.02f);
  REQUIRE(guessed.shown.x < 0.6f * tracked.shown.x);
  // And as much again once it was tracked in three bodies.
  guessed.Draw(PlayerPointingAt(0.05f, 0.0f), 40);
  REQUIRE(guessed.shown.x > 0.04f);
}

TEST_CASE("hand_cursor_goes_evenly_between_bodies", "[nui]") {
  // 0.3 m/s: 5 mm for each picture.
  Screen screen;
  for (int body = 0; body < 45; ++body) {
    if (body == 30) {
      screen.longest_step = 0.0f;
    }
    screen.Draw(PlayerPointingAt(-0.2f + 0.01f * float(body), 0.0f));
  }
  REQUIRE(screen.longest_step < 0.0062f);
}

TEST_CASE("hand_cursor_follows_a_hand_that_jumps_and_stays", "[nui]") {
  Screen screen;
  screen.Draw(PlayerPointingAt(-0.1f, 0.0f), 15);
  screen.Draw(PlayerPointingAt(0.15f, 0.0f), 15);
  REQUIRE(screen.shown.x > 0.12f);
}

TEST_CASE("hand_cursor_stays_when_the_body_sways", "[nui]") {
  // Shoulders and head to and fro by 4 cm in 2 s, and the hand stays.
  Screen screen;
  screen.Draw(PlayerPointingAt(0.0f, 0.0f), 30);
  for (int i = 0; i < 180; ++i) {
    HandCursor::Body body = PlayerPointingAt(0.0f, 0.0f);
    const float sway = 0.04f * std::sin(float(i) / 60.0f * 6.2832f);
    for (HandCursor::Joint* joint :
         {&body.head, &body.shoulder_center, &body.shoulder_left,
          &body.shoulder_right}) {
      joint->x += sway;
    }
    screen.Draw(body);
  }
  REQUIRE(screen.farthest < 0.001f);
}

TEST_CASE("hand_cursor_goes_along_with_a_player_who_steps_aside", "[nui]") {
  // The whole player goes 30 cm to the side, hand and all. The held shoulders
  // follow to within 5 cm.
  Screen screen;
  screen.Draw(PlayerPointingAt(0.0f, 0.0f), 60);
  HandCursor::Body body = PlayerPointingAt(0.0f, 0.0f);
  for (HandCursor::Joint* joint :
       {&body.head, &body.shoulder_center, &body.shoulder_left,
        &body.shoulder_right, &body.hand_left, &body.hand_right}) {
    joint->x += 0.3f;
  }
  screen.Draw(body, 240);
  REQUIRE(std::abs(screen.shown.x) < 0.06f);
}

TEST_CASE("hand_cursor_travels_to_the_other_hand", "[nui]") {
  Screen screen;
  HandCursor::Body body = PlayerPointingAt(0.2f, 0.0f);
  screen.Draw(body, 15);
  // 10 cm inside the left shoulder's middle.
  body.hand_left = {-0.2f, 0.25f, 1.45f, 2};
  // Not for a hand that is there for a few bodies.
  screen.longest_step = 0.0f;
  screen.Draw(body, 3);
  screen.Draw(PlayerPointingAt(0.2f, 0.0f), 10);
  REQUIRE(screen.longest_step < 0.001f);
  // And no jump to one that stays.
  screen.Draw(body, 30);
  REQUIRE(screen.shown.x == Approx(0.1f).margin(0.005));
  REQUIRE(screen.longest_step < 0.05f);
}

TEST_CASE("hand_cursor_stays_without_the_hand", "[nui]") {
  Screen screen;
  HandCursor::Body body = PlayerPointingAt(0.2f, 0.0f);
  screen.Draw(body, 15);
  screen.longest_step = 0.0f;
  body.hand_right.state = 0;
  REQUIRE(!screen.cursor.AddBody(body, screen.time));
  // Fewer bodies than the other hand needs to take over.
  screen.Draw(body, 2);
  screen.Draw(PlayerPointingAt(0.2f, 0.0f), 10);
  REQUIRE(screen.longest_step < 0.001f);
}

TEST_CASE("hand_cursor_stays_with_a_hand_that_moves_fast", "[nui]") {
  // From side to side at up to 2 m/s, the other one held as high.
  Screen screen;
  for (int i = 0; i < 90; ++i) {
    const float x = 0.2f * std::sin(float(i) / 3.0f);
    HandCursor::Body body = PlayerPointingAt(x, 0.0f);
    body.hand_left = {-0.2f, 0.25f, 1.62f, 2};
    screen.Draw(body);
  }
  screen.Draw(PlayerPointingAt(0.2f, 0.0f), 30);
  REQUIRE(screen.shown.x > 0.15f);
}

}  // namespace test
}  // namespace nui
}  // namespace kernel
}  // namespace xe
