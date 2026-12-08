// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

// The head meshes first person keeps out of the eye's view, kept apart from
// the engine calls so the tests run it on plain pointers.
namespace uht::re {

// A mesh kept out of the eye's view, the value the game had on it (what it is
// put back to) and the value last set in its place.
struct HiddenMesh {
    void* mesh = nullptr;
    std::uint32_t was = 0;
    std::uint32_t set = 0;
};

// Brings `hidden` to `wanted`, once a frame while the view is from the eye,
// with each wanted mesh's value at `hiddenValue`. A mesh no longer wanted gets
// the game's value back, unless it is gone (`alive` false). A new one is noted
// and set. One still hidden whose value is not the one last set (the game sets
// its own meshes, as for a cut scene) is noted with the game's new value and
// set again. `read(mesh)` reads the value and `write(mesh, value)` sets it.
template <class Alive, class Read, class Write>
void KeepHidden(std::vector<HiddenMesh>& hidden, const std::vector<void*>& wanted, std::uint32_t hiddenValue, Alive&& alive, Read&& read,
                Write&& write) {
    for (auto it = hidden.begin(); it != hidden.end();) {
        if (std::find(wanted.begin(), wanted.end(), it->mesh) != wanted.end()) {
            ++it;
            continue;
        }
        if (alive(it->mesh)) write(it->mesh, it->was);
        it = hidden.erase(it);
    }
    for (void* mesh : wanted) {
        const auto it = std::find_if(hidden.begin(), hidden.end(), [mesh](const HiddenMesh& h) { return h.mesh == mesh; });
        const std::uint32_t now = read(mesh);
        if (it == hidden.end()) {
            hidden.push_back({mesh, now, hiddenValue});
        } else {
            if (now != it->set) it->was = now;
            it->set = hiddenValue;
        }
        if (now != hiddenValue) write(mesh, hiddenValue);
    }
}

// Gives every hidden mesh that is not gone the game's value back, and forgets
// them.
template <class Alive, class Write>
void ShowHidden(std::vector<HiddenMesh>& hidden, Alive&& alive, Write&& write) {
    for (const HiddenMesh& h : hidden)
        if (alive(h.mesh)) write(h.mesh, h.was);
    hidden.clear();
}

// The eye's render output, with `bit` taken out of the outputs it draws so a
// mesh drawn only to `bit` is left out of its view and still drawn in a
// mirror whose layer was made while the output had `bit`.
struct MaskedOutput {
    void* output = nullptr;
    // The game's outputs, and what was last set in their place.
    std::uint32_t was = 0;
    std::uint32_t set = 0;
};

// Takes `bit` out of `output`'s outputs once a frame while the view is from
// the eye, or gives them all back while `open`. An output that is not the one
// masked last gives the last its outputs back first, unless it is gone.
// Outputs the game changes are noted as the game's.
template <class Alive, class Read, class Write>
void KeepMasked(MaskedOutput& masked, void* output, std::uint32_t bit, bool open, Alive&& alive, Read&& read, Write&& write) {
    const std::uint32_t now = read(output);
    if (masked.output != output) {
        if (masked.output && alive(masked.output) && read(masked.output) == masked.set) write(masked.output, masked.was);
        masked.output = output;
        masked.was = now;
    } else if (now != masked.set) {
        masked.was = now;
    }
    masked.set = open ? masked.was : masked.was & ~bit;
    if (now != masked.set) write(output, masked.set);
}

// Gives the masked output the game's outputs back, unless it is gone or the
// game has set its own since.
template <class Alive, class Read, class Write>
void Unmask(MaskedOutput& masked, Alive&& alive, Read&& read, Write&& write) {
    if (masked.output && alive(masked.output) && read(masked.output) == masked.set) write(masked.output, masked.was);
    masked = {};
}

// A via.render.Mirror's layer takes the bits the eye's output has when the
// layer is made and keeps them while the mirror stops and starts drawing, so
// one made while the output is masked never draws the head. RebuildMirrors has
// each mirror make its layer again with the output open: for a few frames the
// head is drawn nowhere (`blank`), the output is opened (`open`) and, a frame
// later, the mirror asked to make its layer again (`remake`); then the output
// is masked and the head drawn only to the mirror's bit again.
struct SeenMirror {
    void* mirror = nullptr;
    // Its light-weight mode when its layer was last made with the output open;
    // the game changing it has the layer made again, masked.
    bool lightWeight = false;
    bool rebuilt = false;
    bool remaking = false;
};

struct MirrorRebuild {
    std::vector<SeenMirror> seen;
    // 0 while no rebuild runs, else the frame of the one running, from 1.
    int step = 0;
};

struct RebuildFrame {
    bool blank = false;
    bool open = false;
};

// The head is drawn nowhere from a frame before the output opens until a frame
// after it is masked again, and the mirror is asked a frame after the output
// opens and two before it is masked, so a render a frame behind the game reads
// them in that order.
inline constexpr int kRebuildOpenFrom = 2;
inline constexpr int kRebuildRemakeAt = 3;
inline constexpr int kRebuildOpenTo = 5;
inline constexpr int kRebuildSteps = 6;

// One frame of rebuilding, while the eye's output is masked. `found` is the
// mirrors in the scene when they were looked for this frame, else null.
// `drawable(mirror)` is whether the engine makes its layer this frame,
// `lightWeight(mirror)` its light-weight mode and `remake(mirror)` asks it to
// make its layer again. A mirror is rebuilt once it is drawable, and again when
// its light-weight mode changes.
template <class Drawable, class LightWeight, class Remake>
RebuildFrame RebuildMirrors(MirrorRebuild& r, const std::vector<void*>* found, Drawable&& drawable, LightWeight&& lightWeight, Remake&& remake) {
    if (found) {
        std::erase_if(r.seen, [found](const SeenMirror& s) { return std::find(found->begin(), found->end(), s.mirror) == found->end(); });
        for (void* mirror : *found)
            if (std::none_of(r.seen.begin(), r.seen.end(), [mirror](const SeenMirror& s) { return s.mirror == mirror; }))
                r.seen.push_back({mirror});
    }
    if (r.step == 0) {
        for (SeenMirror& s : r.seen) {
            s.remaking = drawable(s.mirror) && (!s.rebuilt || lightWeight(s.mirror) != s.lightWeight);
            if (s.remaking) r.step = 1;
        }
        if (r.step == 0) return {};
    }
    const int step = r.step;
    if (step == kRebuildRemakeAt)
        for (const SeenMirror& s : r.seen)
            if (s.remaking) remake(s.mirror);
    if (step == kRebuildSteps) {
        for (SeenMirror& s : r.seen)
            if (s.remaking) {
                s.rebuilt = true;
                s.lightWeight = lightWeight(s.mirror);
                s.remaking = false;
            }
        r.step = 0;
    } else {
        ++r.step;
    }
    return {true, step >= kRebuildOpenFrom && step <= kRebuildOpenTo};
}

// Stops a running rebuild; its mirrors are rebuilt later.
inline void StopRebuild(MirrorRebuild& r) {
    r.step = 0;
    for (SeenMirror& s : r.seen) s.remaking = false;
}

// Has every mirror rebuilt again, as for a new eye's output. A running rebuild
// runs its frames out, its mirrors no longer counted as rebuilt by it.
inline void ForgetRebuilt(MirrorRebuild& r) {
    for (SeenMirror& s : r.seen) {
        s.rebuilt = false;
        s.remaking = false;
    }
}

}  // namespace uht::re
