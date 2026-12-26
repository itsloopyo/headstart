// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "discovery.h"
#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_reflection.h>

// Primitive components kept out of one player's own view through its
// controller's HiddenPrimitiveComponents, which the engine reads into the
// player's view whatever actor it is drawn from (Hogwarts Legacy draws through
// a camera actor of its own, so bOwnerNoSee hides nothing, run h6). Shadows,
// mirrors and scene captures still draw them.
namespace uht::first_person {

namespace cu = ::cameraunlock::unreal;

class PlayerHidden {
public:
    // Throws when the build's PlayerController has no HiddenPrimitiveComponents
    // of weak pointers or KismetStringLibrary:LeftPad is missing.
    PlayerHidden(const ue::Discovery& discovery, const cu::Reflection& refl);

    // Game thread: `component` is in `controller`'s list after this; false,
    // with `why`, when it cannot be put there.
    bool Hide(std::uintptr_t controller, std::uintptr_t component, std::string& why);
    // Game thread: whether `component` is in `controller`'s list, whoever put it there.
    bool Holds(std::uintptr_t controller, std::uintptr_t component) const;
    // Game thread: `component` is out of `controller`'s list.
    void Show(std::uintptr_t controller, std::uintptr_t component);

private:
    // TWeakObjectPtr: the object's index and the serial number its item holds.
    struct Weak {
        std::int32_t index = 0, serial = 0;
    };
    struct Header {
        std::uintptr_t data = 0;
        std::int32_t num = 0, max = 0;
    };
    // A buffer from the game's own allocator, so the engine can grow and free
    // the array as its own: an FString's, taken from the call that made it
    // (LeftPad of an empty string, whose frame starts zeroed).
    bool GameBuffer(Header& out, std::string& why);

    const ue::Discovery& d_;
    std::size_t list_ = 0;  // PlayerController.HiddenPrimitiveComponents
    // FUObjectItem::SerialNumber's offset in an item, found at the first Hide
    // and, while too few objects have a serial number to tell it, looked for
    // again at most every kSerialRetryMs; never again once it is ambiguous.
    std::optional<std::size_t> serial_;
    std::string serialWhy_;
    bool serialFinal_ = false;
    std::uint64_t serialTriedMs_ = 0;
    std::uintptr_t stringLibrary_ = 0;
    cu::ScriptFunction leftPad_;
};

}  // namespace uht::first_person
