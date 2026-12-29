// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

namespace uht::respawn::dev {

// Development builds only: the game's voice set-up answers as it does with voice_enabled at 0, so it makes no
// capture device in this process. The game sets voice up as soon as its window is made, before it reads
// profile.cfg, so its own setting comes too late. Waits for engine.dll, then logs "voice is off in process <pid>".
// Throws, with nothing changed, where the code is not the one this was read from or voice is up already.
void KeepVoiceOff();

// Writes "return false" over the start of a function in this process's memory. It is no MinHook detour because
// BackendFatal disables those: on 29 Dec 2026 a profile that did not load took the voice hook out with it, 0.4 s
// after "voice is off" was logged, and the game opened the microphone.
void MakeRefuse(void* function);

}  // namespace uht::respawn::dev
