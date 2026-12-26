/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// By MMagTech.

#include "xenia/apu/audio_capture_queue.h"

#include "third_party/catch/include/catch.hpp"

namespace xe {
namespace apu {
namespace test {

namespace {

using Queue = AudioCaptureQueue<int>;

// Submits frames numbered from 0, |burst| at a time, and captures one per tic.
// Returns the time the last one waited, in frames.
int Run(Queue& queue, int& submitted, int tics, int burst) {
  int waited = -1;
  for (int tic = 0; tic < tics; ++tic) {
    if (tic % burst == 0) {
      for (int i = 0; i < burst; ++i) {
        queue.Push(submitted++);
      }
    }
    int frame;
    if (queue.Pop(frame)) {
      waited = submitted - 1 - frame;
    }
  }
  return waited;
}

}  // namespace

TEST_CASE("CAPTURE_EVERY_FRAME_ONCE", "[audio_capture_queue]") {
  Queue queue;
  int submitted = 0;
  // Until the wait has settled.
  Run(queue, submitted, 4 * Queue::kPopsPerTrim, 4);
  const uint32_t lost = queue.lost();
  int last = -1;
  for (int tic = 0; tic < 10000; ++tic) {
    if (tic % 4 == 0) {
      for (int i = 0; i < 4; ++i) {
        queue.Push(submitted++);
      }
    }
    int frame = -1;
    REQUIRE(queue.Pop(frame));
    if (last >= 0) {
      REQUIRE(frame == last + 1);
    }
    last = frame;
  }
  REQUIRE(queue.lost() == lost);
}

TEST_CASE("CAPTURE_WAIT_IS_THE_SAME_AT_EVERY_START", "[audio_capture_queue]") {
  // However many frames had piled up before the first capture.
  int waits[3];
  const int piled_up[3] = {0, 9, 40};
  for (int i = 0; i < 3; ++i) {
    Queue queue;
    int submitted = 0;
    for (int j = 0; j < piled_up[i]; ++j) {
      queue.Push(submitted++);
    }
    waits[i] = Run(queue, submitted, 4000, 2);
  }
  REQUIRE(waits[0] >= 0);
  REQUIRE(waits[0] == waits[1]);
  REQUIRE(waits[0] == waits[2]);
}

TEST_CASE("CAPTURE_STARTS_AGAIN_AFTER_SILENCE", "[audio_capture_queue]") {
  Queue queue;
  int submitted = 0;
  const int waited = Run(queue, submitted, 4000, 2);
  int frame;
  while (queue.Pop(frame)) {
  }
  REQUIRE(queue.size() == 0);
  // The first frame waits for a few more, then all come.
  const int first = submitted;
  for (size_t i = 0; i + 1 < Queue::kStartFrames; ++i) {
    queue.Push(submitted++);
    REQUIRE_FALSE(queue.Pop(frame));
  }
  queue.Push(submitted++);
  REQUIRE(queue.Pop(frame));
  REQUIRE(frame == first);
  REQUIRE(Run(queue, submitted, 4000, 2) == waited);
}

TEST_CASE("CAPTURE_NEVER_PILES_UP", "[audio_capture_queue]") {
  Queue queue;
  for (int i = 0; i < 1000; ++i) {
    queue.Push(i);
  }
  REQUIRE(queue.size() == Queue::kMaximumFrames);
  int frame;
  REQUIRE(queue.Pop(frame));
  REQUIRE(frame == 1000 - int(Queue::kMaximumFrames));
}

}  // namespace test
}  // namespace apu
}  // namespace xe
