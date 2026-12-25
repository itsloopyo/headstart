// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "frame_settings.h"
#include "runtime.h"
#include "stereo_engine.h"
#include "unity_engine.h"

namespace uht::unity {

// What HDRP draws for each of its cameras, by the settings it keeps on the camera itself, for a camera that draws an
// eye of a VR headset. HDRP takes a lens to look straight ahead unless it is told that it is lopsided, as an eye's
// is. What a camera's lens does to a flat picture, and what is worked out from the frame before, is off
// (TemporalEffects says why).
class HdrpSettings {
public:
    HdrpSettings(Runtime& rt, const Engine& engine);

    // What this HDRP keeps elsewhere, for the log; empty when a camera can draw an eye.
    const std::string& Missing() const { return missing_; }

    // Whether `cam` has settings of its own, which the three below need.
    bool Has(il::Object* cam) const { return engine_.ComponentOf(cam, data_) != nullptr; }
    // HDRP drops what it knows of the frames before for a camera that is off while it draws another. Held on, it
    // does not. From before the game's own frame until Release, as is the rest from LikeAnEye.
    void KeepHistory(il::Object* cam);
    void LikeAnEye(il::Object* cam);
    void Release();

private:
    struct Held {
        il::Object* data;
        CameraFrameSettings was;
        // With ours over it, while it draws like an eye.
        bool eye = false;
        bool history = false;
        GcHold hold;
    };

    Held& Hold(il::Object* cam);
    CameraFrameSettings Read(il::Object* data) const;
    void Write(il::Object* data, const CameraFrameSettings& s) const;
    // Where a field is from the start of an object of the camera's data, through the structs it is in.
    std::size_t Offset(const char* path);
    // -1 where it is not among them.
    int Bit(il::Class* fields, const char* name);
    void Lacks(const std::string& name);
    template <class T>
    static T& At(il::Object* o, std::size_t offset) {
        return *reinterpret_cast<T*>(reinterpret_cast<char*>(o) + offset);
    }

    Runtime& rt_;
    const Engine& engine_;
    std::string missing_;
    il::Class* data_ = nullptr;
    std::size_t custom_ = 0, history_ = 0;
    std::size_t mask_[2]{}, bits_[2]{};
    // The bits that are ours for an eye, and which of those are on.
    Bits128 ours_, on_;
    std::vector<Held> held_;
};

}  // namespace uht::unity
