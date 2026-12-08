// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "bones.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <string>

#include <cameraunlock/logging/file_log.h>

#include "classes.h"
#include "game.h"

namespace uht::asobo::bones {
namespace {

namespace log = ::cameraunlock::logging;
using classes::Plausible;

// A bound on the slots read, well above the 873 of Amicia's skeleton (rig run plague-a, 2026-11-24).
constexpr std::uint32_t kMostSlots = 8192;

// The fourth row (the place) of the row-major matrix at `matrix`.
std::optional<V3> Place(std::uintptr_t matrix) {
    float m[16];
    if (!Plausible(matrix) || !cameraunlock::memory::SafeCopy(m, matrix, sizeof m)) return std::nullopt;
    for (const float v : m)
        if (!std::isfinite(v)) return std::nullopt;
    return V3{m[12], m[13], m[14]};
}

}  // namespace

std::uintptr_t SkeletonOf(const found::Skeleton& s, std::uintptr_t node) {
    const std::uint32_t flags = game::Read<std::uint32_t>(node + s.nodeFlags).value_or(0);
    if (!((flags >> s.lodBit) & 1)) return 0;
    const std::uintptr_t lod = game::Read<std::uintptr_t>(node + s.lod).value_or(0);
    const std::uintptr_t data = game::Read<std::uintptr_t>(node + s.lodData).value_or(0);
    if (!Plausible(lod) || !Plausible(data)) return 0;
    if (game::Read<std::uint16_t>(lod + s.lodKind).value_or(0) != s.lodKindSkinned) return 0;
    if (game::Read<std::uint32_t>(data + s.handleCount).value_or(0) == 0) return 0;
    const std::uintptr_t handle = game::Read<std::uintptr_t>(data + s.handles).value_or(0);
    const std::uintptr_t object = Plausible(handle) ? game::Read<std::uintptr_t>(handle).value_or(0) : 0;
    if (!Plausible(object)) return 0;
    // The check the game's getter makes before it takes the skeleton (discover.h Skeleton).
    if (game::Read<std::uint32_t>(handle + s.handleSerial) != game::Read<std::uint32_t>(object + s.objectSerial)) return 0;
    const std::uintptr_t skeleton = game::Read<std::uintptr_t>(object + s.objectSkeleton).value_or(0);
    return Plausible(skeleton) ? skeleton : 0;
}

std::optional<V3> Bone::World(std::uintptr_t node) {
    const found::Skeleton& s = layout_;
    const std::uintptr_t skeleton = Plausible(node) ? SkeletonOf(s, node) : 0;
    if (!skeleton) {
        missing_ = "the player's character is not drawn through a skeleton the backend reads";
        return std::nullopt;
    }
    const std::uint32_t count = game::Read<std::uint32_t>(skeleton + s.boneCount).value_or(0);
    const std::uintptr_t slots = game::Read<std::uintptr_t>(skeleton + s.bones).value_or(0);
    if (count == 0 || !Plausible(slots)) {
        missing_ = "the player's skeleton holds no bones the backend reads";
        return std::nullopt;
    }
    if (count > kMostSlots) {
        missing_ = "the player's skeleton counts " + std::to_string(count) + " bone slots, more than the backend reads";
        return std::nullopt;
    }
    const auto keyed = [&](std::uint32_t slot) -> std::uintptr_t {
        const std::uintptr_t bone = game::Read<std::uintptr_t>(slots + 8 * std::uintptr_t{slot}).value_or(0);
        return Plausible(bone) && game::Read<std::uint64_t>(bone + s.boneKey).value_or(0) == key_ ? bone : 0;
    };
    if (skeleton == searched_ && count == searchedCount_) {
        missing_ = "the player's skeleton has no bone with the profile's head_bone key";
        return std::nullopt;
    }
    std::uintptr_t bone = skeleton == skeleton_ && slot_ < count ? keyed(slot_) : 0;
    if (!bone) {
        for (std::uint32_t slot = 0; slot < count && !bone; ++slot)
            if ((bone = keyed(slot))) slot_ = slot;
        skeleton_ = bone ? skeleton : 0;
    }
    if (!bone) {
        searched_ = skeleton;
        searchedCount_ = count;
        missing_ = "the player's skeleton has no bone with the profile's head_bone key";
        return std::nullopt;
    }
    searched_ = 0;
    const std::optional<V3> model = Place(game::Read<std::uintptr_t>(bone + s.boneModel).value_or(0));
    float w[16];
    const std::uintptr_t world = game::Read<std::uintptr_t>(node + s.nodeWorld).value_or(0);
    if (!model || !Plausible(world) || !cameraunlock::memory::SafeCopy(w, world, sizeof w)) {
        missing_ = "the head bone's or the character's matrix did not read";
        return std::nullopt;
    }
    const V3& p = *model;
    const V3 out{p.x * w[0] + p.y * w[4] + p.z * w[8] + w[12], p.x * w[1] + p.y * w[5] + p.z * w[9] + w[13],
                 p.x * w[2] + p.y * w[6] + p.z * w[10] + w[14]};
    if (!std::isfinite(out.x) || !std::isfinite(out.y) || !std::isfinite(out.z)) {
        missing_ = "the head bone's world place is not a number";
        return std::nullopt;
    }
    missing_.clear();
    return out;
}

bool Body::Learn(std::uintptr_t skeleton) {
    const found::Skeleton& s = layout_;
    bones_.clear();
    folded_.clear();
    matrices_.clear();
    now_.clear();
    angle_ = 0;
    skeleton_ = 0;
    refused_ = skeleton;
    refusedMs_ = GetTickCount64();
    const std::uint32_t count = game::Read<std::uint32_t>(skeleton + s.boneCount).value_or(0);
    const std::uintptr_t slots = game::Read<std::uintptr_t>(skeleton + s.bones).value_or(0);
    if (count == 0 || count > kMostSlots || !Plausible(slots)) {
        missing_ = "the player's skeleton holds no bones the backend reads";
        return false;
    }
    std::vector<std::uintptr_t> bones;
    std::vector<Slot> kept;
    std::map<std::uintptr_t, std::size_t> index;
    std::set<std::uintptr_t> seen;
    for (std::uint32_t slot = 0; slot < count; ++slot) {
        const std::uintptr_t bone = game::Read<std::uintptr_t>(slots + 8 * std::uintptr_t{slot}).value_or(0);
        const std::uintptr_t matrix = Plausible(bone) ? game::Read<std::uintptr_t>(bone + s.boneModel).value_or(0) : 0;
        if (!Plausible(matrix)) continue;
        if (!seen.insert(matrix).second) {
            missing_ = "two of the player's bones share one model matrix, which the backend does not turn";
            return false;
        }
        index[bone] = bones.size();
        bones.push_back(bone);
        kept.push_back({slot, game::Read<std::uint64_t>(bone + s.boneKey).value_or(0)});
    }
    const auto head = std::find_if(bones.begin(), bones.end(),
                                   [&](std::uintptr_t b) { return game::Read<std::uint64_t>(b + s.boneKey).value_or(0) == headKey_; });
    if (head == bones.end()) {
        missing_ = "the player's skeleton has no bone with the profile's head_bone key";
        return false;
    }
    const std::uintptr_t neck = game::Read<std::uintptr_t>(*head + s.boneParent).value_or(0);
    if (!index.count(neck)) {
        missing_ = "the head bone's parent is not a bone of its skeleton, so the bones' parents are not read as the backend expects";
        return false;
    }
    // The node does not turn with the body (rig run plague-c: holding D, the
    // node's facing stayed put while the hips' forward row turned), so the
    // body's facing is read from the chest, the neck's parent: held to the
    // hips, the chest swung across the view as she walked (rig run plague-e).
    const std::uintptr_t chest = game::Read<std::uintptr_t>(neck + s.boneParent).value_or(0);
    if (!index.count(chest)) {
        missing_ = "the neck bone's parent is not a bone of its skeleton, so the body's facing is not read";
        return false;
    }
    std::vector<bool> folded(bones.size(), false);
    std::size_t foldedCount = 0;
    for (std::size_t i = 0; i < bones.size(); ++i) {
        std::uintptr_t b = bones[i];
        for (int up = 0; up < 64 && index.count(b); ++up) {
            if (b == neck) {
                folded[i] = true;
                ++foldedCount;
                break;
            }
            b = game::Read<std::uintptr_t>(b + s.boneParent).value_or(0);
        }
    }
    neck_ = index[neck];
    chest_ = index[chest];
    folded_ = std::move(folded);
    matrices_.resize(bones.size());
    now_.resize(bones.size());
    bones_ = std::move(bones);
    slots_ = std::move(kept);
    slotsAt_ = slots;
    slotCount_ = count;
    skeleton_ = skeleton;
    refused_ = 0;
    if (skeleton == logged_) return true;
    logged_ = skeleton;
    log::Line("first person: the player's skeleton has %zu bones; the neck and the %zu bones hung from it are hidden at the eye", bones_.size(),
              foldedCount - 1);
    return true;
}

bool Body::Pose(std::uintptr_t node, const V3& forward, double share, bool hideHead) {
    const std::uintptr_t skeleton = Plausible(node) ? SkeletonOf(layout_, node) : 0;
    if (!skeleton) {
        missing_ = "the player's character is not drawn through a skeleton the backend reads";
        return false;
    }
    if (skeleton == skeleton_ && !Same(skeleton)) {
        // The game may have freed these bones and made new ones at the same
        // address: what was written is put back only where memory still holds it.
        PutBack();
        skeleton_ = 0;
    }
    if (skeleton != skeleton_) {
        PutBack();
        // A refused skeleton is tried again after this long.
        constexpr unsigned long long kRetryMs = 3000;
        if ((skeleton == refused_ && GetTickCount64() - refusedMs_ < kRetryMs) || !Learn(skeleton)) return false;
    }
    float w[16];
    const std::uintptr_t world = game::Read<std::uintptr_t>(node + layout_.nodeWorld).value_or(0);
    if (!Plausible(world) || !cameraunlock::memory::SafeCopy(w, world, sizeof w)) {
        missing_ = "the character's matrix did not read";
        return false;
    }
    const double rr = w[0] * w[0] + w[1] * w[1] + w[2] * w[2], ff = w[8] * w[8] + w[9] * w[9] + w[10] * w[10];
    if (!(rr > 1e-8) || !(ff > 1e-8)) {
        missing_ = "the character's matrix is not a turn";
        return false;
    }
    // What the game left this frame in the buffer each bone is drawn from: a
    // matrix still as written was not written again.
    for (std::size_t i = 0; i < bones_.size(); ++i) {
        now_[i] = nullptr;
        const std::uintptr_t at = game::Read<std::uintptr_t>(bones_[i] + layout_.boneModel).value_or(0);
        std::array<float, 16> mem;
        // A bone whose matrix does not read this frame is left as the game has it.
        if (!Plausible(at) || !cameraunlock::memory::SafeCopy(mem.data(), at, sizeof mem)) continue;
        std::array<Matrix, 2>& pair = matrices_[i];
        Matrix* m = pair[0].at == at ? &pair[0] : pair[1].at == at ? &pair[1] : nullptr;
        if (!m) {
            // A buffer not seen before takes the place of the one seen longest ago.
            if (!Restore(pair[0])) {
                PutBack();
                Refuse(skeleton);
                missing_ = "a bone's model matrix could not be put back";
                return false;
            }
            pair[0] = pair[1];
            pair[1] = Matrix{at};
            m = &pair[1];
        }
        Matrix& other = m == &pair[0] ? pair[1] : pair[0];
        // Memory still as written was not written again; memory as written in the
        // other buffer was copied from it by the game, turn and all.
        if (!(m->ours && mem == m->written)) m->game = other.ours && mem == other.written ? other.game : mem;
        now_[i] = m;
    }
    if (!now_[chest_] || !now_[neck_]) {
        missing_ = "the chest's or the neck's model matrix did not read";
        PutBack();
        return false;
    }
    // The view's heading and the chest's in the character's own space, as angles from its +z towards its +x.
    const double x = (forward.x * w[0] + forward.y * w[1] + forward.z * w[2]) / rr, z = (forward.x * w[8] + forward.y * w[9] + forward.z * w[10]) / ff;
    const float* chest = now_[chest_]->game.data();
    if (x * x + z * z > 1e-8 && chest[8] * chest[8] + chest[10] * chest[10] > 1e-8f) {
        double a = std::remainder(std::atan2(x, z) - std::atan2(chest[8], chest[10]), 2 * kPi);
        // With the view about behind her, the turn keeps the side it had, so a
        // swoop does not swing her one way and then the other.
        if (std::abs(a - angle_) > kPi) {
            const double unwrapped = a + (angle_ > 0 ? 2 * kPi : -2 * kPi);
            if (std::abs(unwrapped) < kPi + 0.5) a = unwrapped;
        }
        angle_ = a;
    }
    const double angle = angle_ * share;
    const float c = static_cast<float>(std::cos(angle)), n = static_cast<float>(std::sin(angle));
    // Row vectors: x' = x R, R taking +z to (sin, 0, cos) and +x to (cos, 0, -sin).
    const auto turn = [&](const float* m, float* out) {
        for (int row = 0; row < 4; ++row) {
            const float mx = m[row * 4], mz = m[row * 4 + 2];
            out[row * 4] = mx * c + mz * n;
            out[row * 4 + 1] = m[row * 4 + 1];
            out[row * 4 + 2] = -mx * n + mz * c;
            out[row * 4 + 3] = m[row * 4 + 3];
        }
    };
    std::array<float, 16> neck;
    turn(now_[neck_]->game.data(), neck.data());
    foldPlace_ = {neck[12], neck[13], neck[14]};
    hidesHead_ = hideHead;
    posed_ = true;
    for (std::size_t i = 0; i < bones_.size(); ++i) {
        if (!now_[i]) continue;
        Matrix& m = *now_[i];
        std::array<float, 16> out;
        turn(m.game.data(), out.data());
        if (!cameraunlock::memory::SafeWriteBytes(m.at, out.data(), sizeof out)) {
            PutBack();
            Refuse(skeleton);
            missing_ = "a bone's model matrix could not be written";
            return false;
        }
        m.written = out;
        m.ours = true;
    }
    missing_.clear();
    return true;
}

bool Body::Same(std::uintptr_t skeleton) const {
    const found::Skeleton& s = layout_;
    if (game::Read<std::uint32_t>(skeleton + s.boneCount).value_or(0) != slotCount_ ||
        game::Read<std::uintptr_t>(skeleton + s.bones).value_or(0) != slotsAt_)
        return false;
    for (std::size_t i = 0; i < bones_.size(); ++i) {
        if (game::Read<std::uintptr_t>(slotsAt_ + 8 * std::uintptr_t{slots_[i].slot}).value_or(0) != bones_[i] ||
            game::Read<std::uint64_t>(bones_[i] + s.boneKey).value_or(0) != slots_[i].key)
            return false;
    }
    return true;
}

void Body::Refuse(std::uintptr_t skeleton) {
    skeleton_ = 0;
    refused_ = skeleton;
    refusedMs_ = GetTickCount64();
}

bool Body::Restore(Matrix& m) {
    if (!m.ours) return true;
    std::array<float, 16> mem;
    if (!cameraunlock::memory::SafeCopy(mem.data(), m.at, sizeof mem)) return false;
    if (mem == m.written && !cameraunlock::memory::SafeWriteBytes(m.at, m.game.data(), sizeof m.game)) return false;
    m.ours = false;
    return true;
}

std::vector<std::uint32_t> Body::HeadSlots() const {
    std::vector<std::uint32_t> out;
    for (std::size_t i = 0; i < bones_.size(); ++i)
        if (folded_[i]) out.push_back(slots_[i].slot);
    return out;
}

void Body::PutBack() {
    if (!posed_) return;
    bool all = true;
    for (std::array<Matrix, 2>& pair : matrices_)
        for (Matrix& m : pair) all = Restore(m) && all;
    // A matrix that could not be read or put back stays marked as written, so it is not taken for the game's.
    posed_ = !all;
}

}  // namespace uht::asobo::bones
