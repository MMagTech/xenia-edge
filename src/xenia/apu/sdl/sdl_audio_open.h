/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_APU_SDL_SDL_AUDIO_OPEN_H_
#define XENIA_APU_SDL_SDL_AUDIO_OPEN_H_

#include <functional>

#include <SDL3/SDL.h>

namespace xe {
namespace apu {
namespace sdl {

// Starts SDL's audio and returns the stream `open` makes, or nullptr if that
// fails or takes too long. SDL waits for the host's sound server without a
// limit, so a server that has stopped answering would otherwise stop the title
// that asked for sound, and everything waiting for it, for good.
//
// `open` runs on a thread of its own and may finish after this has returned,
// so it must not refer to anything that may be gone by then. It should leave
// the stream paused, and log its own failure, as SDL keeps errors per thread.
//
// Close what this returns with CloseAudioStream.
SDL_AudioStream* OpenAudioStream(std::function<SDL_AudioStream*()> open);
void CloseAudioStream(SDL_AudioStream* stream);

}  // namespace sdl
}  // namespace apu
}  // namespace xe

#endif  // XENIA_APU_SDL_SDL_AUDIO_OPEN_H_
