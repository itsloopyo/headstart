// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

#include "field_way.h"
#include "runtime.h"
#include "stereo_engine.h"
#include "unity_engine.h"

namespace uht::unity {

// What a game works out from the frame before: temporal anti-aliasing, which another kind stands in for,
// and motion blur, which is off. One camera draws both eyes, so in 3D the frame before is the other eye's.
// Inside a VR headset what a camera's lens does to a flat picture is off as well: the middle of an eye's picture
// is not where the eye looks, so what bends or darkens it round its middle does so elsewhere for the other eye, and
// the player's own eyes focus. HDRP's own of those are HdrpSettings'.
// Each choice of the game's is its own again once the frame is done, so its settings menu reads what the
// player chose. The Mono host's Seams/TemporalEffects.cs; here each choice is written in the field it is
// kept in, as a build may have no setter.
class TemporalEffects {
public:
    enum class For { Stereo, Headset };
    TemporalEffects(Runtime& rt, const Engine& engine, For what);

    // Before the frame's first camera draws.
    void Hold(const std::vector<il::Object*>& cameras);
    // After the frame's last camera has drawn, and wherever 3D stops part-way.
    void Release();

private:
    // A bool or an enum in a class of the game's, or in what one of its fields leads to.
    struct Choice {
        il::Class* on = nullptr;
        FieldWay way;
        il::Class* type = nullptr;
        std::size_t size = 0;
        // What stands in for a temporal value; 0 for a switch.
        std::int32_t instead = 0;
        // The temporal values: 1 for a switch.
        std::vector<std::int32_t> temporal;
    };
    struct Held {
        const Choice* choice;
        il::Object* on;
        std::int32_t was;
        GcHold hold;
    };

    void Add(std::vector<Choice>& to, const char* type, const std::string& path);
    void Hold(const Choice& choice, il::Object* on);
    void FindInVolumes();
    static std::int32_t Read(const Choice& choice, il::Object* on);
    static void Write(const Choice& choice, il::Object* on, std::int32_t value);
    std::string Named(const Choice& choice, std::int32_t value);

    Runtime& rt_;
    const Engine& engine_;
    // What the log's lines start with, and what is drawn.
    const char* const who_;
    const char* const what_;
    std::vector<Choice> cameras_;
    std::vector<Choice> volumes_;
    // On the pipeline's asset; empty where it has nothing temporal.
    std::vector<Choice> pipeline_;
    const il::Method* findAll_ = nullptr;
    // What the classes of `volumes_` derive from.
    std::vector<il::Class*> volumeBases_;
    struct InVolume {
        const Choice* choice;
        il::Object* component;
    };
    std::vector<InVolume> inVolumes_;
    std::vector<GcHold> inVolumesHold_;
    unsigned long long lookAgain_ = 0;
    std::vector<Held> held_;
    std::unordered_set<const Choice*> said_;
};

}  // namespace uht::unity
