/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// By MMagTech.

#ifndef XENIA_APU_AUDIO_CAPTURE_QUEUE_H_
#define XENIA_APU_AUDIO_CAPTURE_QUEUE_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <utility>

namespace xe {
namespace apu {

// Hands the frames a client submits to whoever captures them, each once and in
// order. Frames are submitted in bursts, on the host's audio clock, and
// captured one per tic on another, so taking the last one submitted repeats
// some and misses others.
//
// The time a frame waits is kept short and the same at every start: a title
// that takes the sound it plays out of the microphones may have measured that
// delay earlier, in another run (the Kinect Tuner's microphone calibration).
template <typename Frame>
class AudioCaptureQueue {
 public:
  // Frames waiting before the first is handed over, for bursts to eat into.
  // As many as the host queue keeps by default. A guess that held in tests.
  static constexpr size_t kStartFrames = 6;
  // Waiting frames beyond these are lost, the oldest first.
  static constexpr size_t kMaximumFrames = 24;
  // Frames kept at the emptiest moment, and how often that is looked at: about
  // 2 seconds.
  static constexpr size_t kSpareFrames = 1;
  static constexpr uint32_t kPopsPerTrim = 375;

  void Push(const Frame& frame) {
    frames_.push_back(frame);
    if (frames_.size() > kMaximumFrames) {
      frames_.pop_front();
      ++lost_;
    }
  }

  // False when there is nothing to hand over: nothing is being played, or it
  // has just started.
  bool Pop(Frame& frame) {
    running_ = frames_.size() >= (running_ ? 1 : kStartFrames);
    if (!running_) {
      return false;
    }
    frame = std::move(frames_.front());
    frames_.pop_front();
    fewest_ = std::min(fewest_, frames_.size());
    if (++pops_ >= kPopsPerTrim) {
      for (; fewest_ > kSpareFrames; --fewest_) {
        frames_.pop_front();
        ++lost_;
      }
      fewest_ = SIZE_MAX;
      pops_ = 0;
    }
    return true;
  }

  size_t size() const { return frames_.size(); }
  // Frames never handed over.
  uint32_t lost() const { return lost_; }

 private:
  std::deque<Frame> frames_;
  bool running_ = false;
  // Fewest frames left by a Pop since the last trim, and the Pops since.
  size_t fewest_ = SIZE_MAX;
  uint32_t pops_ = 0;
  uint32_t lost_ = 0;
};

}  // namespace apu
}  // namespace xe

#endif  // XENIA_APU_AUDIO_CAPTURE_QUEUE_H_
