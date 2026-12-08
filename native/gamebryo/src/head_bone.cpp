// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "head_bone.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/logging/log_limit.h>
#include <cameraunlock/memory/safe_memory.h>

#include "live.h"
#include "view_math.h"

namespace uht::gamebryo::head {
namespace {

namespace log = cameraunlock::logging;

// Bounds on a tree read out of the game's memory, not expected sizes.
constexpr int kMaxDepth = 64;
constexpr int kMaxNodes = 4096;
constexpr std::uint16_t kMaxChildren = 1024;
constexpr ULONGLONG kSearchEveryMs = 1000;
constexpr ULONGLONG kReportEveryMs = 5000;
// The turn off the game's head below which it is not reported.
constexpr double kReportedTurnDegrees = 5.0;
// A transform as stored: rotation (row-major), translate, scale.
constexpr std::size_t kTransformBytes = 13 * sizeof(float);
constexpr std::size_t kRotationBytes = 9 * sizeof(float);

struct Written {
    std::uint32_t at;
    std::size_t bytes;
    float before[13];
    float after[13];
};

std::string g_bone;
ULONGLONG g_searchedAt = 0;
std::uint32_t g_root = 0;
std::uint32_t g_node = 0;
std::vector<Written> g_written;
ULONGLONG g_reportedAt = 0;
log::LogLimit g_turnLines{12};

// Whether [at, at+n) is committed memory that can be read (and written, for
// `write`) without touching a guard page. The skeleton search follows
// pointers the game holds, and a stale one can point into another thread's
// stack guard page: touching it raises a guard-page exception (not an access
// violation), and handling one would take the guard from that thread's stack.
// So such memory is never touched.
// Each page's protection as live::Protection gave it. A search reads
// thousands of dwords and most land on a few pages, so each pass (one Turn,
// one Restore) asks once per page; ForgetPages starts every pass afresh.
std::unordered_map<std::uintptr_t, std::uint32_t> g_pages;

void ForgetPages() { g_pages.clear(); }

bool Accessible(std::uint32_t at, std::size_t n, bool write) {
    if (n == 0 || n > UINT32_MAX - at) return false;
    const DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                           PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    const DWORD writable = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    const std::uintptr_t first = at & ~std::uintptr_t{0xFFF};
    const std::uintptr_t pages = (((static_cast<std::uintptr_t>(at) + n - 1) & ~std::uintptr_t{0xFFF}) - first) / 0x1000 + 1;
    for (std::uintptr_t k = 0; k < pages; ++k) {
        const std::uintptr_t page = first + k * 0x1000;
        auto known = g_pages.find(page);
        if (known == g_pages.end()) known = g_pages.emplace(page, live::Protection(page)).first;
        if (!(known->second & (write ? writable : readable))) return false;
    }
    return true;
}

bool Read(std::uint32_t at, void* out, std::size_t n) {
    return Accessible(at, n, false) && cameraunlock::memory::SafeCopy(out, at, n);
}

bool Write(std::uint32_t at, const void* from, std::size_t n) {
    return Accessible(at, n, true) && cameraunlock::memory::SafeWriteBytes(at, from, n);
}

std::uint32_t Rd(std::uint32_t at) {
    std::uint32_t v = 0;
    return at && Read(at, &v, sizeof(v)) ? v : 0;
}

bool IsNode(std::uint32_t object) {
    if (!object || object % 4) return false;
    const auto& tables = live::B().nodeVtables;
    return std::find(tables.begin(), tables.end(), Rd(object)) != tables.end();
}

bool NamedBone(std::uint32_t node) {
    char text[128] = {};
    const std::uint32_t at = Rd(node + live::L().objectName);
    if (!at || !Read(at, text, std::min(sizeof(text) - 1, g_bone.size() + 1))) return false;
    return g_bone == text;
}

std::uint32_t LocalAt() { return live::L().nodeLocalPosition - kRotationBytes; }
std::uint32_t WorldAt() { return live::L().cameraTransform; }

template <class Fn>
void ForEachChild(std::uint32_t node, Fn&& fn) {
    if (node != g_root && !IsNode(node)) return;
    const Layout& l = live::L();
    const std::uint32_t data = Rd(node + l.nodeChildren);
    std::uint16_t count = 0;
    if (!data || !Read(node + l.nodeChildCount, &count, sizeof(count)) || count > kMaxChildren) return;
    for (std::uint16_t i = 0; i < count; ++i) {
        const std::uint32_t child = Rd(data + i * 4);
        if (child && Rd(child + l.nodeParent) == node) fn(child);
    }
}

std::uint32_t Search(std::uint32_t node, int depth, int& visited) {
    if (depth > kMaxDepth || ++visited > kMaxNodes) return 0;
    if (NamedBone(node)) return node;
    std::uint32_t found = 0;
    ForEachChild(node, [&](std::uint32_t child) {
        if (!found) found = Search(child, depth + 1, visited);
    });
    return found;
}

// The player's third-person 3D, as its Get3D override returns it outside first
// person: the node in the object the player holds at +playerRenderState. It is
// a BSFadeNode, which has no MSVC RTTI in either game, so it is known by where
// the game keeps it and by its children naming it as their parent, not by its
// vtable.
std::uint32_t ThirdPersonRoot(std::uint8_t* player) {
    const Layout& l = live::L();
    const std::uint32_t state = Rd(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(player)) + l.playerRenderState);
    return state ? Rd(state + l.renderStateNode) : 0;
}

std::uint32_t FindBone(std::uint8_t* player) {
    const std::uint32_t root = ThirdPersonRoot(player);
    if (!root) {
        g_root = 0;
        return 0;
    }
    const ULONGLONG now = GetTickCount64();
    if (root == g_root && g_node && NamedBone(g_node)) return g_node;
    if (root == g_root && now - g_searchedAt < kSearchEveryMs) return 0;
    g_searchedAt = now;
    g_root = root;
    int visited = 0;
    const std::uint32_t node = Search(root, 0, visited);
    if (node && node != g_node) log::Line("head: %s found in the third-person skeleton (%d nodes looked at)", g_bone.c_str(), visited);
    return g_node = node;
}

bool Put(std::uint32_t at, const float* value, std::size_t bytes) {
    Written w{at, bytes};
    if (!Read(at, w.before, bytes)) return false;
    std::memcpy(w.after, value, bytes);
    if (!Write(at, value, bytes)) return false;
    g_written.push_back(w);
    return true;
}

void ComposeBelow(std::uint32_t node, const float world[13], int depth, int& visited) {
    if (depth > kMaxDepth) return;
    ForEachChild(node, [&](std::uint32_t child) {
        if (++visited > kMaxNodes) return;
        float local[13], childWorld[13];
        if (!Read(child + LocalAt(), local, kTransformBytes)) return;
        ComposeWorld(world, local, childWorld);
        if (!Put(child + WorldAt(), childWorld, kTransformBytes)) return;
        ComposeBelow(child, childWorld, depth + 1, visited);
    });
}

}  // namespace

void Install(std::string bone) {
    g_bone = std::move(bone);
    log::Line("head: %s turns with the head in the third-person skeleton", g_bone.c_str());
}

void Turn(const float clean[9], const float posed[9]) {
    Restore();
    if (g_bone.empty()) return;
    std::uint8_t* player = live::Player();
    if (!player) return;
    const std::uint32_t node = FindBone(player);
    if (!node) return;
    const std::uint32_t parent = Rd(node + live::L().nodeParent);
    float parentWorld[13], world[13], local[13];
    if (!IsNode(parent) || !Read(parent + WorldAt(), parentWorld, kTransformBytes) ||
        !Read(node + WorldAt(), world, kTransformBytes) || !Read(node + LocalAt(), local, kTransformBytes))
        return;
    float turned[13], localRotation[9];
    TurnInPlace(clean, posed, world, turned);
    std::memcpy(turned + 9, world + 9, 4 * sizeof(float));
    LocalRotationUnder(parentWorld, turned, localRotation);
    if (!Put(node + LocalAt(), localRotation, kRotationBytes) || !Put(node + WorldAt(), turned, kTransformBytes)) {
        Restore();
        return;
    }
    int visited = 0;
    ComposeBelow(node, turned, 0, visited);
    const ULONGLONG now = GetTickCount64();
    if (now - g_reportedAt >= kReportEveryMs && !g_turnLines.Spent()) {
        float trace = 0;
        for (int i = 0; i < 9; ++i) trace += world[i] * turned[i];
        const double degrees = std::acos(std::max(-1.0, std::min(1.0, (trace - 1.0) / 2.0))) * 180.0 / kPi;
        if (degrees >= kReportedTurnDegrees) {
            g_reportedAt = now;
            if (const char* more = g_turnLines.Take())
                log::Line("head: %s turned %.1f deg off the game's, %d nodes below it composed again%s", g_bone.c_str(), degrees,
                          visited, more);
        }
    }
}

void Restore() {
    ForgetPages();  // Turn starts here too, so each frame's pass asks afresh
    for (auto it = g_written.rbegin(); it != g_written.rend(); ++it) {
        float now[13];
        if (Read(it->at, now, it->bytes) && std::memcmp(now, it->after, it->bytes) == 0) Write(it->at, it->before, it->bytes);
    }
    g_written.clear();
}

}  // namespace uht::gamebryo::head
