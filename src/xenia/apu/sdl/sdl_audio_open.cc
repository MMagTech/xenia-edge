/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/apu/sdl/sdl_audio_open.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#include "xenia/base/logging.h"
#include "xenia/helper/sdl/sdl_helper.h"

namespace xe {
namespace apu {
namespace sdl {

namespace {

// A working sound server answers within milliseconds.
constexpr std::chrono::seconds kOpenTimeout(5);

// Opens given up on that SDL is still in. It may hold its own locks there, so
// nothing else is asked of it until they're through.
std::atomic<uint32_t> opens_stuck = 0;

struct PendingOpen {
  std::mutex mutex;
  std::condition_variable done_cond;
  bool done = false;
  bool given_up = false;
  SDL_AudioStream* stream = nullptr;
};

}  // namespace

SDL_AudioStream* OpenAudioStream(std::function<SDL_AudioStream*()> open) {
  if (opens_stuck) {
    XELOGW("SDL: the sound server still isn't answering, going without sound");
    return nullptr;
  }

  auto pending = std::make_shared<PendingOpen>();
  std::thread([pending, open = std::move(open)]() {
    SDL_AudioStream* stream = nullptr;
    // SDL's subsystem reference counts are kept by the helper, under its lock.
    if (xe::helper::sdl::SDLHelper::InitAudio()) {
      stream = open();
      if (!stream) {
        xe::helper::sdl::SDLHelper::QuitAudio();
      }
    }

    std::unique_lock<std::mutex> lock(pending->mutex);
    if (!pending->given_up) {
      pending->stream = stream;
      pending->done = true;
      // Under the lock, so that the opener can't be gone yet.
      pending->done_cond.notify_one();
      return;
    }
    lock.unlock();
    XELOGI("SDL: the sound server answered after all");
    if (stream) {
      CloseAudioStream(stream);
    }
    --opens_stuck;
  }).detach();

  std::unique_lock<std::mutex> lock(pending->mutex);
  if (!pending->done_cond.wait_for(lock, kOpenTimeout,
                                   [&]() { return pending->done; })) {
    pending->given_up = true;
    ++opens_stuck;
    XELOGE("SDL: the sound server didn't answer in {} s, going without sound",
           kOpenTimeout.count());
    return nullptr;
  }
  return pending->stream;
}

void CloseAudioStream(SDL_AudioStream* stream) {
  // Streams made by SDL_OpenAudioDeviceStream own the logical device under
  // them, and close it when destroyed.
  SDL_DestroyAudioStream(stream);
  xe::helper::sdl::SDLHelper::QuitAudio();
}

}  // namespace sdl
}  // namespace apu
}  // namespace xe
