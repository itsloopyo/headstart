// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_hook.h"

#include <Windows.h>

#include <atomic>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include <cameraunlock/hooks/vtable_slot.h>
#include <cameraunlock/logging/file_log.h>

#include "camera_frame.h"
#include "telemetry.h"

namespace uht::kunos::view {
namespace {

namespace log = ::cameraunlock::logging;

// void Compute(Camera* this, float blend, void* out, const void* base)
using ComputeFn = void(__fastcall*)(void*, float, void*, const void*);

unsigned g_transformOffset = 0;
uht::view::PoseApplier* g_applier = nullptr;
std::atomic<DWORD> g_thread{0};
std::optional<telemetry::Status> g_loggedStatus;  // none, so the first is logged

bool Moved(const SharedView& a, const SharedView& b) {
    return a.location.x != b.location.x || a.location.y != b.location.y || a.location.z != b.location.z ||
           a.rotation.pitch != b.rotation.pitch || a.rotation.yaw != b.rotation.yaw || a.rotation.roll != b.rotation.roll;
}

// The applier keeps one frame's state, so the first thread to compute a camera
// owns it.
bool OnOwnerThread() {
    const DWORD current = GetCurrentThreadId();
    DWORD owner = g_thread.load(std::memory_order_relaxed);
    if (owner == 0 && g_thread.compare_exchange_strong(owner, current)) owner = current;
    return owner == current;
}

telemetry::Status ReadSessionStatus() {
    const telemetry::Status status = telemetry::Read();
    if (status != g_loggedStatus) {
        g_loggedStatus = status;
        log::Line("telemetry: session %s", telemetry::Name(status));
    }
    return status;
}

void Apply(void* self, void* out) {
    float* t = reinterpret_cast<float*>(static_cast<std::uint8_t*>(out) + g_transformOffset);
    const SharedView clean = FromTransform(t);
    SharedView v = clean;
    // A camera computed on another thread takes the pose the owner's last computed.
    if (!OnOwnerThread()) {
        g_applier->ApplyLast(v.location, v.rotation);
    } else {
        const telemetry::Status status = ReadSessionStatus();
        g_applier->Compute(reinterpret_cast<std::uintptr_t>(self), v.location, v.rotation, 0,
                           [status] { return telemetry::HeldBy(status); }, {});
    }
    if (Moved(v, clean)) ToTransform(v, t);
}

// One detour per class, each holding its own original, so the per-frame path
// has no lookup from `this` back to its class.
template <std::size_t I>
struct Detour {
    static inline ComputeFn original = nullptr;
    static void __fastcall Thunk(void* self, float blend, void* out, const void* base) {
        original(self, blend, out, base);
        Apply(self, out);
    }
};

template <std::size_t... I>
constexpr std::pair<void*, ComputeFn*> Entry(std::size_t i, std::index_sequence<I...>) {
    std::pair<void*, ComputeFn*> out{nullptr, nullptr};
    ((i == I ? (out = {reinterpret_cast<void*>(&Detour<I>::Thunk), &Detour<I>::original}, 0) : 0), ...);
    return out;
}

std::pair<void*, ComputeFn*> DetourFor(std::size_t i) { return Entry(i, std::make_index_sequence<kMaxCameras>{}); }

void** SlotOf(const Found& found, const Camera& camera, std::uintptr_t moduleBase) {
    return reinterpret_cast<void**>(moduleBase + camera.vtable) + found.slot;
}

// Each slot must still hold what discovery read; the detours call those.
void TakeOriginals(const Found& found, std::uintptr_t moduleBase) {
    for (std::size_t i = 0; i < found.cameras.size(); ++i) {
        const Camera& c = found.cameras[i];
        void** slot = SlotOf(found, c, moduleBase);
        if (*slot != reinterpret_cast<void*>(moduleBase + c.function))
            throw std::runtime_error(c.name + "'s slot " + std::to_string(found.slot) + " no longer holds what discovery read");
        *DetourFor(i).second = reinterpret_cast<ComputeFn>(*slot);
    }
}

void PatchSlots(const Found& found, std::uintptr_t moduleBase) {
    ::cameraunlock::hooks::SlotSwaps patched;
    for (std::size_t i = 0; i < found.cameras.size(); ++i) {
        const Camera& c = found.cameras[i];
        try {
            patched.Swap(SlotOf(found, c, moduleBase), DetourFor(i).first, c.name + "'s camera compute");
        } catch (const std::exception& e) {
            try {
                patched.RestoreAll();
            } catch (const std::exception& back) {
                throw std::runtime_error("patching " + c.name + "'s slot failed (" + e.what() + "), and " + back.what());
            }
            throw std::runtime_error("patching " + c.name + "'s slot failed: " + e.what());
        }
        log::Line("view: %s vtable RVA 0x%X slot %u patched (was RVA 0x%X)", c.name.c_str(), c.vtable, found.slot, c.function);
    }
}

}  // namespace

void Install(const Found& found, std::uintptr_t moduleBase, uht::view::Session& session, bool horizonLean) {
    if (found.cameras.size() > kMaxCameras)
        throw std::runtime_error("the profile names " + std::to_string(found.cameras.size()) + " camera classes, and the backend hooks at most " +
                                 std::to_string(kMaxCameras));
    g_transformOffset = found.transformOffset;
    g_applier = new uht::view::PoseApplier(session);
    g_applier->SetHorizonLean(horizonLean);
    g_applier->SetZoomCompensation(false);
    TakeOriginals(found, moduleBase);
    PatchSlots(found, moduleBase);
}

}  // namespace uht::kunos::view
