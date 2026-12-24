// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "runtime.h"

namespace uht::unity {

// The canvases that lie over the screen, which URP and HDRP draw into the scene's own picture since Unity 2021.2
// (SupportedRenderingFeatures.rendersUIOverlay). Told not to, Unity draws them once the pipeline is done, as it
// always did. The Mono host's Seams/PipelineUi.cs.
class PipelineUi {
public:
    explicit PipelineUi(Runtime& rt);

    // Before each camera draws as well: URP takes them back every time it is asked to render.
    void Take();
    void GiveBack();

private:
    bool& Draws() const;

    Runtime& rt_;
    // Null where the pipeline has never drawn them.
    il::Field* draws_ = nullptr;
    const il::Method* active_ = nullptr;
    bool took_ = false;
};

}  // namespace uht::unity
