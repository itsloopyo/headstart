// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "check.h"
#include "hidden_meshes.h"

namespace {

void Check(bool ok, const std::string& what) {
    ++uht::test::g_checks;
    if (!ok) {
        ++uht::test::g_failures;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

using uht::re::HiddenMesh;

// Meshes by address, each with its value (drawn or not, or the render outputs
// it is drawn to), and the ones freed.
struct Meshes {
    std::map<void*, std::uint32_t> drawn;
    std::set<void*> gone;
    int sets = 0;
    std::uint32_t hiddenValue = 0;

    void Keep(std::vector<HiddenMesh>& hidden, const std::vector<void*>& wanted) {
        uht::re::KeepHidden(
            hidden, wanted, hiddenValue, [this](void* m) { return !gone.count(m); }, [this](void* m) { return drawn.at(m); },
            [this](void* m, std::uint32_t v) {
                ++sets;
                drawn.at(m) = v;
            });
    }
    void Show(std::vector<HiddenMesh>& hidden) {
        uht::re::ShowHidden(
            hidden, [this](void* m) { return !gone.count(m); }, [this](void* m, std::uint32_t v) {
                ++sets;
                drawn.at(m) = v;
            });
    }
};

void TestHideAndShow() {
    int faceAt = 0, hairAt = 0;
    void* face = &faceAt;
    void* hair = &hairAt;
    Meshes m;
    m.drawn = {{face, 1}, {hair, 0}};
    std::vector<HiddenMesh> hidden;
    m.Keep(hidden, {face, hair});
    Check(!m.drawn[face] && !m.drawn[hair] && hidden.size() == 2, "both meshes are undrawn");
    m.Show(hidden);
    Check(m.drawn[face] && !m.drawn[hair] && hidden.empty(), "each goes back as the game had it: the hair stays undrawn");
}

void TestGameDrawsAgain() {
    int faceAt = 0;
    void* face = &faceAt;
    Meshes m;
    m.drawn = {{face, 0}};
    std::vector<HiddenMesh> hidden;
    m.Keep(hidden, {face});
    m.drawn[face] = 1;
    m.Keep(hidden, {face});
    Check(!m.drawn[face], "a mesh the game draws again while hidden is undrawn again");
    m.Show(hidden);
    Check(m.drawn[face], "and goes back drawn, the game's last wish");
    m.drawn[face] = 0;
    m.Keep(hidden, {face});
    const int sets = m.sets;
    m.Keep(hidden, {face});
    Check(m.sets == sets, "a mesh that stays undrawn is not set again each frame");
}

void TestMeshSwapped() {
    int oldAt = 0, newAt = 0;
    void* old = &oldAt;
    void* fresh = &newAt;
    Meshes m;
    m.drawn = {{old, 1}, {fresh, 1}};
    std::vector<HiddenMesh> hidden;
    m.Keep(hidden, {old});
    m.Keep(hidden, {fresh});
    Check(m.drawn[old] && !m.drawn[fresh] && hidden.size() == 1 && hidden[0].mesh == fresh,
          "a mesh the field no longer holds is drawn again and its successor undrawn");
    m.gone.insert(fresh);
    m.drawn[fresh] = 0;
    m.Keep(hidden, {});
    Check(hidden.empty() && !m.drawn[fresh], "a freed mesh is let go without being touched");
    m.Keep(hidden, {old, old});
    Check(hidden.size() == 1 && !m.drawn[old], "a mesh named twice is hidden once");
    m.Show(hidden);
    Check(m.drawn[old], "and drawn again once");
}

// Drawn only to the mirror's output, each mesh goes back to the outputs the
// game had on it, the game's latest when it set its own while hidden.
void TestMirrorOnlyOutputs() {
    int faceAt = 0, hairAt = 0;
    void* face = &faceAt;
    void* hair = &hairAt;
    Meshes m;
    m.hiddenValue = 16;
    m.drawn = {{face, 31}, {hair, 3}};
    std::vector<HiddenMesh> hidden;
    m.Keep(hidden, {face, hair});
    Check(m.drawn[face] == 16 && m.drawn[hair] == 16, "both meshes are drawn only to the mirror's output");
    m.drawn[hair] = 31;
    m.Keep(hidden, {face, hair});
    Check(m.drawn[hair] == 16, "outputs the game sets while hidden are taken back to the mirror's");
    m.Show(hidden);
    Check(m.drawn[face] == 31 && m.drawn[hair] == 31, "and each goes back to the game's latest outputs");
    m.drawn[face] = 16;
    m.Keep(hidden, {face});
    const int sets = m.sets;
    m.Keep(hidden, {face});
    Check(m.sets == sets, "a mesh already at the hidden value is not set");
}

// Drawn nowhere for a few frames and then only to the mirror's output again,
// a mesh still goes back to the game's outputs, not to one set in between.
void TestHiddenValueChanges() {
    int faceAt = 0;
    void* face = &faceAt;
    Meshes m;
    m.drawn = {{face, 31}};
    std::vector<HiddenMesh> hidden;
    m.hiddenValue = 16;
    m.Keep(hidden, {face});
    m.hiddenValue = 0;
    m.Keep(hidden, {face});
    Check(m.drawn[face] == 0, "the mesh is drawn nowhere");
    m.hiddenValue = 16;
    m.Keep(hidden, {face});
    Check(m.drawn[face] == 16, "and only to the mirror's output again");
    m.Show(hidden);
    Check(m.drawn[face] == 31, "and goes back to the game's outputs");
}

// Render outputs by address, each with its outputs, and the ones freed.
struct Outputs {
    std::map<void*, std::uint32_t> bits;
    std::set<void*> gone;
    int sets = 0;

    void Keep(uht::re::MaskedOutput& masked, void* output, bool open = false) {
        uht::re::KeepMasked(
            masked, output, 16, open, [this](void* o) { return !gone.count(o); }, [this](void* o) { return bits.at(o); },
            [this](void* o, std::uint32_t v) {
                ++sets;
                bits.at(o) = v;
            });
    }
    void Unmask(uht::re::MaskedOutput& masked) {
        uht::re::Unmask(
            masked, [this](void* o) { return !gone.count(o); }, [this](void* o) { return bits.at(o); },
            [this](void* o, std::uint32_t v) {
                ++sets;
                bits.at(o) = v;
            });
    }
};

void TestMaskedOutput() {
    int mainAt = 0, otherAt = 0;
    void* main = &mainAt;
    void* other = &otherAt;
    Outputs o;
    o.bits = {{main, 31}, {other, 31}};
    uht::re::MaskedOutput masked;
    o.Keep(masked, main);
    Check(o.bits[main] == 15, "the eye's output leaves the mirror's bit out");
    const int sets = o.sets;
    o.Keep(masked, main);
    Check(o.sets == sets, "an output already masked is not set each frame");
    o.bits[main] = 7 | 16;
    o.Keep(masked, main);
    Check(o.bits[main] == 7 && masked.was == 23, "outputs the game sets while masked are masked again and noted as the game's");
    o.Keep(masked, other);
    Check(o.bits[main] == 23 && o.bits[other] == 15, "a new camera output is masked and the last gets the game's back");
    int thirdAt = 0;
    void* third = &thirdAt;
    o.bits[third] = 31;
    o.gone.insert(other);
    o.Keep(masked, third);
    Check(o.bits[other] == 15 && o.bits[third] == 15, "a freed last output is left untouched when the camera's changes");
    o.gone.erase(other);
    o.Keep(masked, other);
    o.bits[third] = 31;
    o.gone.insert(other);
    o.Unmask(masked);
    Check(o.bits[other] == 15 && !masked.output, "a freed output is let go without being touched");
    o.Keep(masked, main);
    o.bits[main] = 1;
    o.Unmask(masked);
    Check(o.bits[main] == 1, "outputs the game set itself are left as the game set them");
}

void TestOpenedOutput() {
    int mainAt = 0;
    void* main = &mainAt;
    Outputs o;
    o.bits = {{main, 31}};
    uht::re::MaskedOutput masked;
    o.Keep(masked, main);
    o.Keep(masked, main, true);
    Check(o.bits[main] == 31 && masked.was == 31, "an opened output has all the game's outputs");
    o.Keep(masked, main);
    Check(o.bits[main] == 15 && masked.was == 31, "and is masked again after, the game's outputs kept");
    o.Unmask(masked);
    Check(o.bits[main] == 31, "and given back");
}

// Mirrors by address, each drawable or not with its light-weight mode, and
// how often each was asked to make its layer again.
struct Mirrors {
    std::map<void*, bool> drawable, lightWeight;
    std::map<void*, int> remade;
    // Whether the output was open on the frame each ask came.
    std::vector<bool> askedOpen;

    uht::re::RebuildFrame Frame(uht::re::MirrorRebuild& r, const std::vector<void*>* found) {
        bool asked = false;
        const uht::re::RebuildFrame frame = uht::re::RebuildMirrors(
            r, found, [this](void* m) { return drawable.at(m); }, [this](void* m) { return lightWeight.at(m); },
            [this, &asked](void* m) {
                ++remade[m];
                asked = true;
            });
        if (asked) askedOpen.push_back(frame.open && opened);
        opened = frame.open;
        return frame;
    }
    // Whether the frame before was open.
    bool opened = false;
    // Frames until a rebuild ends, with what each did.
    std::vector<uht::re::RebuildFrame> Run(uht::re::MirrorRebuild& r, const std::vector<void*>* found) {
        std::vector<uht::re::RebuildFrame> frames{Frame(r, found)};
        while (r.step != 0) frames.push_back(Frame(r, nullptr));
        return frames;
    }
};

void TestRebuildMirrors() {
    int aAt = 0, bAt = 0;
    void* a = &aAt;
    void* b = &bAt;
    Mirrors m;
    m.drawable = {{a, true}, {b, false}};
    m.lightWeight = {{a, false}, {b, false}};
    uht::re::MirrorRebuild r;
    const std::vector<void*> found{a, b};
    const auto frames = m.Run(r, &found);
    Check(frames.size() == uht::re::kRebuildSteps, "a rebuild takes its frames");
    bool blank = true, openInside = true, shutAtEnds = !frames.front().open && !frames.back().open;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        blank = blank && frames[i].blank;
        const int step = static_cast<int>(i) + 1;
        if (step >= uht::re::kRebuildOpenFrom && step <= uht::re::kRebuildOpenTo) openInside = openInside && frames[i].open;
    }
    Check(blank && openInside && shutAtEnds, "the head is drawn nowhere while the output is open, and a frame either side");
    Check(m.remade[a] == 1 && !m.remade.count(b), "only the drawable mirror is asked to make its layer again, once");
    Check(m.askedOpen.size() == 1 && m.askedOpen[0], "it is asked on an open frame after another open one");
    Check(!m.Frame(r, nullptr).blank, "a rebuilt mirror is left alone");
    m.drawable[b] = true;
    m.Run(r, nullptr);
    Check(m.remade[a] == 1 && m.remade[b] == 1, "a mirror rebuilt once drawable, and the other not again");
    m.lightWeight[a] = true;
    m.Run(r, nullptr);
    Check(m.remade[a] == 2, "a mirror whose light-weight mode the game changed is rebuilt again");
    const std::vector<void*> onlyB{b};
    Check(!m.Frame(r, &onlyB).blank && r.seen.size() == 1, "a mirror no longer in the scene is forgotten");
    uht::re::ForgetRebuilt(r);
    m.Run(r, nullptr);
    Check(m.remade[b] == 2, "a new eye's output has every mirror rebuilt again");
    m.drawable[b] = false;
    m.lightWeight[b] = true;
    m.Frame(r, nullptr);
    m.drawable[b] = true;
    for (int i = 0; i < uht::re::kRebuildRemakeAt; ++i) m.Frame(r, nullptr);
    uht::re::StopRebuild(r);
    m.Run(r, nullptr);
    Check(m.remade[b] == 4, "a rebuild stopped part way is run again from the start");
    m.lightWeight[b] = false;
    for (int i = 0; i < uht::re::kRebuildRemakeAt; ++i) m.Frame(r, nullptr);
    uht::re::ForgetRebuilt(r);
    const std::size_t left = m.Run(r, nullptr).size();
    Check(left == uht::re::kRebuildSteps - uht::re::kRebuildRemakeAt, "a rebuild the eye's output changed under runs its frames out");
    m.Run(r, nullptr);
    Check(m.remade[b] == 6, "and its mirror is rebuilt again for the new output");
    m.drawable[b] = false;
    m.Frame(r, nullptr);
    m.drawable[b] = true;
    Check(!m.Frame(r, nullptr).blank, "a rebuilt mirror that stops and starts drawing keeps its layer and is left alone");
}

}  // namespace

void RunHiddenMeshTests() {
    TestHideAndShow();
    TestGameDrawsAgain();
    TestMeshSwapped();
    TestMirrorOnlyOutputs();
    TestMaskedOutput();
    TestHiddenValueChanges();
    TestOpenedOutput();
    TestRebuildMirrors();
}
