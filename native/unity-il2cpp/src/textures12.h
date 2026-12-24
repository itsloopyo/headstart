// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "runtime.h"
#include "stereo_engine.h"

struct ID3D12Resource;

namespace uht::unity {

// Textures of ours on Direct3D 12 as the engine's own, for it to copy into: it says nowhere when its GPU work on a
// texture of its own is done, or how that is laid out.
class Textures12 {
public:
    explicit Textures12(Runtime& rt);

    // The first member this build has no way to.
    const std::string& Missing() const { return missing_; }

    il::Object* Wrap(ID3D12Resource* ours, int width, int height) const;
    // All of `from` into `to`, as far to its right as `x`.
    void Copy(il::Object* from, int width, int height, il::Object* to, int x) const;

private:
    void FindWrap();

    Runtime& rt_;
    std::string missing_;
    il::Class* texture2D_ = nullptr;
    StaticMember copy_;
    EngineMember hideFlagsSet_;
    const il::Method* wrap_ = nullptr;
    // What the constructor takes after the native texture.
    enum class Rest { None, Bool, BoolBoolString, BoolLimit } rest_ = Rest::None;
};

}  // namespace uht::unity
