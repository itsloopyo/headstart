// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The three kinds of head first person reads and dresses: Bully's packed
// hierarchy, a GTA III ped's RwFrames and a skinned ped's RpHAnimHierarchy.

#include "rw_first_person.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "memory.h"
#include "rw_live.h"
#include "rw_packed.h"
#include "rw_types.h"

namespace uht::rw::first_person {
namespace {

namespace log = cameraunlock::logging;

using frame::Ltm;
using frame::Modelling;
using mem::U32;

// A body's heading from its matrix: a GTA entity's matrix holds right, forward and up.
std::string BodyOf(const Affine& body, double& heading) {
    if (OrthonormalError(body) > kMostSkew) return "the body's matrix is scaled or sheared";
    const V3 forward = Flat(body.y);
    if (Length(forward) < 1e-3) return "the body faces straight up or down";
    heading = HeadingRadians(Normalized(forward));
    return {};
}

// Bully's packed hierarchy, posed in the world inside the draw.
class PackedSkeleton : public Skeleton {
public:
    explicit PackedSkeleton(const profile::FirstPerson& s) : s_(s) {}

    std::string Head(V3& out) override {
        Read h;
        if (std::string why = ReadHierarchy(h); !why.empty()) return why;
        out = Load(reinterpret_cast<const float*>(h.matrices + static_cast<std::size_t>(h.head) * CurrentLayout().hierarchyMatrixSize + hier::kPosition));
        return Finite(out) ? std::string() : "the head's position is not a number";
    }

    std::string Body(double& heading) override {
        if (s_.heading.empty()) return "the profile names no heading for the body";
        const std::optional<double> h = live::Number(s_.heading);
        if (!h || !std::isfinite(*h)) return s_.heading + " cannot be read";
        heading = *h;
        return {};
    }

    std::string Dress(bool hide, double turn) override {
        if ((!hide && turn == 0) || !writes_.empty()) return {};
        Read h;
        std::string why = ReadHierarchy(h);
        if (why.empty() && hide && (h.hierarchy != subtreeOf_ || h.head != subtreeHead_ || subtree_.size() != static_cast<std::size_t>(h.count))) {
            const std::uintptr_t nodes = U32(h.hierarchy + CurrentLayout().hierarchyNodes);
            if (!nodes || !cameraunlock::memory::RangeReadable(nodes, static_cast<std::size_t>(h.count) * CurrentLayout().hierarchyNodeSize)) {
                why = "the player's hierarchy nodes cannot be read";
            } else {
                std::vector<std::uint32_t> flags(static_cast<std::size_t>(h.count));
                for (int i = 0; i < h.count; ++i)
                    flags[static_cast<std::size_t>(i)] = U32(nodes + static_cast<std::size_t>(i) * CurrentLayout().hierarchyNodeSize + CurrentLayout().hierarchyNodeFlags);
                subtree_ = skeleton::Subtree(skeleton::Parents(flags), h.head);
                subtreeOf_ = h.hierarchy;
                subtreeHead_ = h.head;
                int hidden = 0;
                for (const bool b : subtree_) hidden += b ? 1 : 0;
                log::Line("first person: the player's hierarchy %p has %d nodes; the head and the %d below it are not drawn from the eye",
                          reinterpret_cast<void*>(h.hierarchy), h.count, hidden - 1);
            }
        }
        if (why.empty() && !cameraunlock::memory::RangeWritable(h.matrices, static_cast<std::size_t>(h.count) * CurrentLayout().hierarchyMatrixSize))
            why = "the player's hierarchy matrices cannot be written";
        if (!why.empty()) return why;
        float head[3];
        std::memcpy(head, reinterpret_cast<const float*>(h.matrices + static_cast<std::size_t>(h.head) * CurrentLayout().hierarchyMatrixSize + hier::kPosition),
                    sizeof head);
        const V3 pivot = Load(head);
        for (int i = 0; i < h.count; ++i) {
            const bool hidden = hide && subtree_[static_cast<std::size_t>(i)];
            if (!hidden && turn == 0) continue;
            Write w;
            w.at = h.matrices + static_cast<std::size_t>(i) * CurrentLayout().hierarchyMatrixSize;
            std::memcpy(w.before, reinterpret_cast<const float*>(w.at), sizeof w.before);
            if (hidden) {
                std::memcpy(w.after + 9, head, sizeof head);
            } else {
                packed::Matrix m{};
                std::memcpy(m.m, w.before, sizeof m.m);
                packed::ToPacked(TurnAboutZ(packed::FromPacked(m), turn, pivot), m);
                std::memcpy(w.after, m.m, sizeof w.after);
            }
            std::memcpy(reinterpret_cast<float*>(w.at), w.after, sizeof w.after);
            writes_.push_back(w);
        }
        return {};
    }

    void Undress() override {
        for (const Write& w : writes_)
            if (cameraunlock::memory::RangeWritable(w.at, sizeof w.after) && std::memcmp(reinterpret_cast<const float*>(w.at), w.after, sizeof w.after) == 0)
                std::memcpy(reinterpret_cast<float*>(w.at), w.before, sizeof w.before);
        writes_.clear();
    }

private:
    struct Write {
        std::uintptr_t at = 0;
        float before[12]{}, after[12]{};
    };
    struct Read {
        std::uintptr_t hierarchy = 0, matrices = 0;
        int count = 0, head = -1;
    };

    // Empty when the head was read; else why not.
    std::string ReadHierarchy(Read& out) {
        out.hierarchy = static_cast<std::uintptr_t>(live::Number(s_.hierarchy).value_or(0));
        if (!out.hierarchy) return s_.hierarchy + " holds no hierarchy";
        if (!cameraunlock::memory::RangeReadable(out.hierarchy, hier::Extent())) return s_.hierarchy + " cannot be read";
        out.count = static_cast<int>(U32(out.hierarchy + CurrentLayout().hierarchyCount));
        out.matrices = U32(out.hierarchy + CurrentLayout().hierarchyMatrices);
        if (out.count <= 0 || out.count > hier::kMostNodes) return "the player's hierarchy has " + std::to_string(out.count) + " nodes";
        if (!out.matrices || !cameraunlock::memory::RangeReadable(out.matrices, static_cast<std::size_t>(out.count) * CurrentLayout().hierarchyMatrixSize))
            return "the player's hierarchy matrices cannot be read";
        const std::uintptr_t head = live::AddressOf(s_.head);
        if (!head) return s_.head + " cannot be found";
        const std::intptr_t at = static_cast<std::intptr_t>(head) - static_cast<std::intptr_t>(out.matrices) - static_cast<std::intptr_t>(hier::kPosition);
        if (at < 0 || at % static_cast<std::intptr_t>(CurrentLayout().hierarchyMatrixSize) != 0 || at / static_cast<std::intptr_t>(CurrentLayout().hierarchyMatrixSize) >= out.count)
            return s_.head + " lies " + std::to_string(at + static_cast<std::intptr_t>(hier::kPosition)) + " bytes into the matrices of a " +
                   std::to_string(out.count) + "-node hierarchy, not at a node's position";
        out.head = static_cast<int>(at / static_cast<std::intptr_t>(CurrentLayout().hierarchyMatrixSize));
        if (out.head != loggedHeadNode_) {
            loggedHeadNode_ = out.head;
            log::Line("first person: the head is node %d of the player's %d", out.head, out.count);
        }
        return {};
    }

    const profile::FirstPerson& s_;
    // The subtree below the head, for the hierarchy and head it was worked out for.
    std::uintptr_t subtreeOf_ = 0;
    int subtreeHead_ = -1;
    std::vector<bool> subtree_;
    std::vector<Write> writes_;
    int loggedHeadNode_ = -1;
};


// A ped drawn from a tree of RwFrames under its clump's frame (GTA III), the
// head one of them. RenderWare makes each frame's world matrix (LTM) from its
// parent's and its own modelling matrix as the camera begins its update, for
// the trees the game moved since; the others keep theirs.
class FrameSkeleton : public Skeleton {
public:
    explicit FrameSkeleton(const profile::FirstPerson& s) : s_(s) {}

    std::string Head(V3& out) override {
        std::uintptr_t head = 0, root = 0;
        if (std::string why = Frames(head, root); !why.empty()) return why;
        out = Load(Ltm(head)->pos);
        return Finite(out) ? std::string() : "the head's position is not a number";
    }

    std::string Body(double& heading) override {
        std::uintptr_t head = 0, root = 0;
        if (std::string why = Frames(head, root); !why.empty()) return why;
        return BodyOf(FromMatrix(*Modelling(root)), heading);
    }

    std::string Dress(bool hide, double turn) override {
        if (!writes_.empty()) return {};
        std::uintptr_t head = 0, root = 0;
        if (std::string why = Frames(head, root); !why.empty()) return why;
        std::vector<std::uintptr_t> tree;
        std::vector<int> parent;
        if (std::string why = skeleton::RootTree(root, tree, parent); !why.empty()) return why;
        const auto headAt = std::find(tree.begin(), tree.end(), head);
        if (headAt == tree.end()) return "the head frame is not in its root's tree";
        std::vector<Affine> modelling = skeleton::ModellingOf(tree);
        const std::size_t h = static_cast<std::size_t>(headAt - tree.begin());
        if (turn != 0) {
            if (OrthonormalError(modelling[0]) > kMostSkew) return "the player's root frame is scaled or sheared";
            // About the head as this frame's modelling places it: the world
            // matrices are last frame's until the camera begins its update.
            const std::vector<Affine> placed = skeleton::Chain(modelling, parent);
            modelling[0] = TurnAboutZ(modelling[0], turn, placed[h].t);
            Put(Modelling(root), modelling[0], true);
        }
        if (hide) {
            modelling[h] = Collapsed(modelling[h]);
            Put(Modelling(head), modelling[h], true);
        }
        const std::vector<Affine> ltm = skeleton::Chain(modelling, parent);
        for (std::size_t i = 0; i < tree.size(); ++i) Put(Ltm(tree[i]), ltm[i], false);
        root_ = root;
        return {};
    }

    void Undress() override {
        if (writes_.empty()) return;
        for (auto it = writes_.rbegin(); it != writes_.rend(); ++it)
            if (it->modelling && cameraunlock::memory::RangeWritable(reinterpret_cast<std::uintptr_t>(it->at), sizeof(Matrix)) &&
                std::memcmp(it->at, &it->after, sizeof(Matrix)) == 0)
                *it->at = it->before;
        writes_.clear();
        // The world matrices as the game's own modelling makes them, as
        // RenderWare would have made them had nothing been turned or hidden.
        std::vector<std::uintptr_t> tree;
        std::vector<int> parent;
        if (!skeleton::FrameOk(root_) || !skeleton::RootTree(root_, tree, parent).empty()) return;
        const std::vector<Affine> ltm = skeleton::Chain(skeleton::ModellingOf(tree), parent);
        for (std::size_t i = 0; i < tree.size(); ++i) ToMatrix(ltm[i], *Ltm(tree[i]));
    }

private:
    struct Write {
        Matrix* at = nullptr;
        Matrix before{}, after{};
        bool modelling = false;
    };

    void Put(Matrix* at, const Affine& value, bool modelling) {
        Write w{at, *at, *at, modelling};
        ToMatrix(value, w.after);
        *at = w.after;
        writes_.push_back(w);
    }

    std::string Frames(std::uintptr_t& head, std::uintptr_t& root) const {
        head = static_cast<std::uintptr_t>(live::Number(s_.headFrame).value_or(0));
        if (!head) return s_.headFrame + " holds no frame";
        if (!skeleton::FrameOk(head)) return s_.headFrame + " does not point at an RwFrame";
        root = U32(head + CurrentLayout().frameRoot);
        if (!skeleton::FrameOk(root)) return "the head frame's root is not an RwFrame";
        if (U32(root + frame::kParent)) return "the head frame's root hangs from a parent";
        return {};
    }

    const profile::FirstPerson& s_;
    std::vector<Write> writes_;
    std::uintptr_t root_ = 0;
};

// A skinned ped (Vice City, San Andreas): drawn from its RpHAnimHierarchy's
// node matrices, which the game poses from the animation before the camera
// begins its update and reads only while it draws.
class SkinnedSkeleton : public Skeleton {
public:
    explicit SkinnedSkeleton(const profile::FirstPerson& s) : s_(s) {}

    std::string Head(V3& out) override {
        skeleton::Hierarchy h;
        int head = -1;
        if (std::string why = Read(h, head); !why.empty()) return why;
        const Matrix* m = reinterpret_cast<const Matrix*>(h.matrices) + head;
        out = (h.flags & skeleton::hanim::kLocalSpace) ? FromMatrix(*Ltm(h.rootFrame)).Point(Load(m->pos)) : Load(m->pos);
        return Finite(out) ? std::string() : "the head's position is not a number";
    }

    std::string Body(double& heading) override {
        skeleton::Hierarchy h;
        int head = -1;
        if (std::string why = Read(h, head); !why.empty()) return why;
        return BodyOf(FromMatrix(*Ltm(h.rootFrame)), heading);
    }

    std::string Dress(bool hide, double turn) override {
        if (!writes_.empty()) return {};
        skeleton::Hierarchy h;
        int head = -1;
        if (std::string why = Read(h, head); !why.empty()) return why;
        const auto n = static_cast<std::size_t>(h.count);
        auto* m = reinterpret_cast<Matrix*>(h.matrices);
        const Affine body = FromMatrix(*Ltm(h.rootFrame));
        const bool local = (h.flags & skeleton::hanim::kLocalSpace) != 0;
        if (local && OrthonormalError(body) > kMostSkew) return "the body's frame is scaled or sheared";
        const std::vector<bool> inHead = hide ? skeleton::Subtree(h.parents, head) : std::vector<bool>(n, false);
        std::vector<Affine> world(n);
        for (std::size_t i = 0; i < n; ++i) world[i] = local ? Compose(body, FromMatrix(m[i])) : FromMatrix(m[i]);
        const V3 pivot = world[static_cast<std::size_t>(head)].t;
        if (turn != 0)
            for (Affine& w : world) w = TurnAboutZ(w, turn, pivot);
        const V3 headAt = world[static_cast<std::size_t>(head)].t;
        const Affine toLocal = InverseRigid(body);
        for (std::size_t i = 0; i < n; ++i) {
            if (turn == 0 && !inHead[i]) continue;
            if (inHead[i]) world[i] = Collapsed({{}, {}, {}, headAt});
            Write w{&m[i], m[i], m[i]};
            ToMatrix(local ? Compose(toLocal, world[i]) : world[i], w.after);
            m[i] = w.after;
            writes_.push_back(w);
        }
        return {};
    }

    void Undress() override {
        for (auto it = writes_.rbegin(); it != writes_.rend(); ++it)
            if (cameraunlock::memory::RangeWritable(reinterpret_cast<std::uintptr_t>(it->at), sizeof(Matrix)) && std::memcmp(it->at, &it->after, sizeof(Matrix)) == 0)
                *it->at = it->before;
        writes_.clear();
    }

private:
    struct Write {
        Matrix* at = nullptr;
        Matrix before{}, after{};
    };

    std::string Read(skeleton::Hierarchy& h, int& head) {
        bool absent = false;
        if (std::string why = skeleton::ReadHierarchy(s_.clump, s_.hierarchyOfClump, s_.hierarchyOfFrame, h, absent); !why.empty()) return why;
        if (absent) return "the player has no skinned hierarchy now";
        head = skeleton::NodeIndex(h, s_.headBone);
        if (head < 0) return "no node in the player's hierarchy has the head_bone ID " + std::to_string(s_.headBone);
        if (head != loggedHeadNode_) {
            loggedHeadNode_ = head;
            log::Line("first person: the head (ID %d) is node %d of the player's %d", s_.headBone, head, h.count);
        }
        return {};
    }

    const profile::FirstPerson& s_;
    std::vector<Write> writes_;
    int loggedHeadNode_ = -1;
};

}  // namespace

std::unique_ptr<Skeleton> MakeSkeleton(const profile::FirstPerson& section) {
    switch (section.kind) {
        case profile::HeadKind::Packed: return std::make_unique<PackedSkeleton>(section);
        case profile::HeadKind::Frame: return std::make_unique<FrameSkeleton>(section);
        case profile::HeadKind::Skinned: return std::make_unique<SkinnedSkeleton>(section);
    }
    throw std::logic_error("a [first_person] head of no known kind");
}

}  // namespace uht::rw::first_person
