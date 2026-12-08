// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "head_hide.h"

#include <Windows.h>

#include <array>
#include <atomic>
#include <cmath>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "game.h"

namespace uht::ctg::head_hide {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;

using SubmitFn = void(__fastcall*)(std::uintptr_t instance, std::uintptr_t views, std::uintptr_t frame);

// Where a character's pieces sit relative to its head bone: each piece's position is the character's root, at its
// feet (rig run sr-fix s4: 1.39 m below the head bone, within 0.12 m of it across the ground).
constexpr float kRootAcrossM = 0.5f, kRootBelowMinM = 0.8f, kRootBelowMaxM = 2.5f;
// A piece of the character starts at the feet or at the neck and lies within 0.7 m of the body's middle on either
// side (the base body, the widest, spans 0.61 m each way), which leaves out a vehicle or a large prop whose origin
// sits under the player. One that reaches higher than kIntoHeadM over the feet reaches into the head, and is hidden
// whole. The face, hair and helmet start at 1.62 to 1.71 m and top out at 1.66 to 1.85 m; the outfit tops out at
// 1.61 m, below the head. The base body under the clothes reaches 1.82 m: it carries a bare head under the helmet,
// which hung in front of the eye at a look down with the other head pieces hidden (rig run sr-fix s7), and with it
// hidden too the torso, legs, sleeves and gloved hands stayed solid, the outfit drawing them.
constexpr float kIntoHeadM = 1.7f, kAcrossM = 0.7f, kStartsAtFeetM = 0.1f, kStartsAtNeckM = 1.4f;
// How many pieces' decisions are logged in a session.
constexpr int kPiecesLogged = 48;

struct Piece {
    std::uintptr_t instance = 0, data = 0;
    bool head = false;
};

found::MultiMesh g_m;
SubmitFn g_original = nullptr;
std::atomic<bool> g_on{false}, g_badBits{false};
std::atomic<float> g_headX{0}, g_headY{0}, g_headZ{0};
SRWLOCK g_lock = SRWLOCK_INIT;
std::array<Piece, 32> g_pieces;
std::size_t g_next = 0;
int g_logged = 0;

template <typename T>
T At(std::uintptr_t at) {
    return *reinterpret_cast<const T*>(at);
}

// Whether the piece `instance` draws with `data` is a head piece; decided once per piece and kept.
bool IsHead(std::uintptr_t instance, std::uintptr_t data, float dx, float below, float dz) {
    AcquireSRWLockShared(&g_lock);
    for (const Piece& p : g_pieces)
        if (p.instance == instance && p.data == data) {
            const bool head = p.head;
            ReleaseSRWLockShared(&g_lock);
            return head;
        }
    ReleaseSRWLockShared(&g_lock);
    const auto* lo = reinterpret_cast<const float*>(data + found::MultiMesh::kBoxMin);
    const auto* hi = reinterpret_cast<const float*>(data + found::MultiMesh::kBoxMax);
    const bool piece = std::fabs(lo[0]) < kAcrossM && std::fabs(hi[0]) < kAcrossM && (lo[1] < kStartsAtFeetM || lo[1] > kStartsAtNeckM);
    const bool head = piece && hi[1] > kIntoHeadM;
    AcquireSRWLockExclusive(&g_lock);
    g_pieces[g_next] = {instance, data, head};
    g_next = (g_next + 1) % g_pieces.size();
    const bool say = g_logged < kPiecesLogged;
    if (say) ++g_logged;
    const bool last = g_logged == kPiecesLogged;
    ReleaseSRWLockExclusive(&g_lock);
    if (say)
        log::Line("first person: a piece of the player's character (its root %.2f m below the head bone, %.2f %.2f m across), bind box y %.2f to "
                  "%.2f, x %.2f to %.2f, is %s%s",
                  below, dx, dz, lo[1], hi[1], lo[0], hi[0], head ? "hidden from the eye" : "kept in view", last ? " (further pieces are not logged)" : "");
    return head;
}

// The mask entry of `instance` whose bits are the views that see it, or null when it has none.
std::uint64_t* MaskOf(std::uintptr_t instance) {
    const std::int32_t index = At<std::int32_t>(instance + g_m.maskIndex);
    if (index == -1) return nullptr;
    const auto masks = At<std::uintptr_t>(At<std::uintptr_t>(instance + g_m.maskOwner) + g_m.maskArray);
    return reinterpret_cast<std::uint64_t*>(masks + 8ull * static_cast<std::uint32_t>(index));
}

// The submit reads the same fields of the instance, so every read here is of memory the game is about to read.
void __fastcall Submit(std::uintptr_t instance, std::uintptr_t views, std::uintptr_t frame) {
    if (!g_on.load(std::memory_order_relaxed)) return g_original(instance, views, frame);
    const auto* at = reinterpret_cast<const float*>(instance + g_m.position);
    const float dx = at[0] - g_headX.load(std::memory_order_relaxed), dz = at[2] - g_headZ.load(std::memory_order_relaxed);
    const float below = g_headY.load(std::memory_order_relaxed) - at[1];
    if (dx * dx + dz * dz > kRootAcrossM * kRootAcrossM || below < kRootBelowMinM || below > kRootBelowMaxM) return g_original(instance, views, frame);
    const auto lods = At<std::uintptr_t>(instance + g_m.lods);
    if (!lods) return g_original(instance, views, frame);
    const auto mesh = At<std::uintptr_t>(lods);
    if (!mesh) return g_original(instance, views, frame);
    const auto data = At<std::uintptr_t>(mesh + g_m.meshData);
    if (!data || !IsHead(instance, data, dx, below, dz)) return g_original(instance, views, frame);
    std::uint64_t* mask = MaskOf(instance);
    if (!mask) return g_original(instance, views, frame);
    const auto renderer = At<std::uintptr_t>(At<std::uintptr_t>(instance + g_m.scene) + g_m.renderer);
    const std::uint32_t first = At<std::uint32_t>(renderer + g_m.mainBit), second = At<std::uint32_t>(renderer + g_m.secondBit);
    if (first > 63 || second > 63) {
        if (!g_badBits.exchange(true))
            log::Line("first person: the head pieces stay in view, the drawn camera's view bits read %u and %u, where a mask has 64", first, second);
        g_on.store(false, std::memory_order_relaxed);
        return g_original(instance, views, frame);
    }
    // Only the two bits are taken and put back, so what another thread changes in the mask meanwhile stays.
    const std::uint64_t bits = (1ull << first) | (1ull << second);
    const auto seen = static_cast<std::uint64_t>(InterlockedAnd64(reinterpret_cast<volatile LONG64*>(mask), ~static_cast<LONG64>(bits)));
    g_original(instance, views, frame);
    InterlockedOr64(reinterpret_cast<volatile LONG64*>(mask), static_cast<LONG64>(seen & bits));
}

bool g_installed = false;

}  // namespace

void Install(const found::MultiMesh& multiMesh) {
    g_m = multiMesh;
    hooks::InstallHookOrThrow(game::At(multiMesh.submit), reinterpret_cast<void*>(&Submit), &g_original, "the multi-mesh submit");
    g_installed = true;
}

bool Installed() { return g_installed; }

void Set(bool on, const volition::V3& head) {
    if (!g_installed || g_badBits.load()) return;
    if (on) {
        g_headX.store(head.x, std::memory_order_relaxed);
        g_headY.store(head.y, std::memory_order_relaxed);
        g_headZ.store(head.z, std::memory_order_relaxed);
    }
    g_on.store(on, std::memory_order_relaxed);
}

}  // namespace uht::ctg::head_hide
