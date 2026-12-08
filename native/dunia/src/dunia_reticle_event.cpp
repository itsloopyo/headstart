// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The crosshair's event form (dunia_reticle_discovery.h, Event): Far Cry
// Primal's crosshair component, by a detour on its update, and Far Cry 4's,
// by a debug register breakpoint on its update's flag test.

#include <Windows.h>

#include <atomic>
#include <cstddef>
#include <cstring>
#include <stdexcept>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/hooks/hw_breakpoint.h>
#include <cameraunlock/logging/file_log.h>
#include "dunia_reticle_parts.h"

namespace uht::duniareticle {
namespace {

namespace log = ::cameraunlock::logging;
using parts::Field;

// The update, (component, float dt); what it leaves in rax is handed back as it was.
using EventUpdateFn = std::uintptr_t(__fastcall*)(void* component, float dt);
using OwnerGetFn = std::uintptr_t(__fastcall*)(std::uintptr_t field);
using DispatchFn = std::uintptr_t(__fastcall*)(void* to, void* event);

constexpr unsigned kLoggedFlips = 10;

struct EventState {
    dunia::reticle::Event ev;
    std::uint32_t place = 0;
    EventUpdateFn update = nullptr;
    bool byBreakpoint = false;
    std::atomic<bool> noDispatch{false};
    std::atomic<std::uint64_t> sentCount{0};
    std::atomic<unsigned> flips{0};
    std::uintptr_t moduleBegin = 0, moduleEnd = 0;
    parts::Sent sent;
};
EventState ge;

// Whether `n` bytes at `at` are committed and readable.
bool Readable(std::uintptr_t at, std::size_t n) {
    MEMORY_BASIC_INFORMATION info{};
    if (!at || !VirtualQuery(reinterpret_cast<const void*>(at), &info, sizeof(info)) || info.State != MEM_COMMIT) return false;
    if (info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
    if (!(info.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
        return false;
    return at + n <= reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
}

// Whether `at` is in the module the crosshair update is in.
bool InGame(std::uintptr_t at) { return at >= ge.moduleBegin && at < ge.moduleEnd; }

// The event built as the update builds it: its vtable, its fields from the
// same globals and values, the owner's id, the place; sent to the owner's
// dispatcher through the same slot.
void SendEvent(std::uintptr_t owner, float x, float y) {
    const dunia::reticle::Event& e = ge.ev;
    alignas(16) std::uint8_t event[dunia::reticle::kEventRoom] = {};
    std::memcpy(event, &e.vtable, sizeof(e.vtable));
    for (std::size_t i = 0; i < e.fieldCount; ++i) {
        const dunia::reticle::EventField& f = e.fields[i];
        if (f.global) std::memcpy(event + f.at, reinterpret_cast<const void*>(f.global), f.size);
        else std::memcpy(event + f.at, &f.value, f.size);
    }
    // The update reads these only on a call that sends; on the others they
    // may not be set up yet, and an owner without them is sent nothing.
    const auto read = [](std::uintptr_t at) -> std::uintptr_t { return Readable(at, 8) ? Field<std::uintptr_t>(at) : 0; };
    const auto entity = read(owner + e.entity);
    const auto to = entity && Readable(entity, 8) ? read(entity + e.dispatcher) : 0;
    const auto vtable = to ? read(to) : 0;
    const auto dispatch = vtable && InGame(vtable) ? read(vtable + e.dispatchCall) : 0;
    if (!dispatch || !InGame(dispatch)) {
        // Logged each time it goes, with how many were sent before, and each
        // time it comes back: a crosshair that stops moving says why.
        // Two owners, one with a dispatcher and one without, would flip it
        // every frame: the first kLoggedFlips are logged.
        if (!ge.noDispatch.exchange(true) && ge.flips.fetch_add(1) < kLoggedFlips)
            log::Line("reticle: an owner (%p) has no event dispatcher in the game's code; its crosshair is not sent (%llu sent before)%s",
                      reinterpret_cast<void*>(owner), static_cast<unsigned long long>(ge.sentCount.load()),
                      ge.flips.load() == kLoggedFlips ? "; later changes are not logged" : "");
        return;
    }
    if (ge.noDispatch.exchange(false) && ge.flips.load() < kLoggedFlips)
        log::Line("reticle: the crosshair's event dispatcher is back; the crosshair is sent again");
    std::memcpy(event + e.id, reinterpret_cast<const void*>(entity), 8);
    const float xy[2] = {x, y};
    std::memcpy(event + e.xy, xy, sizeof(xy));
    // The HUD's handling of the event runs game code, here inside a debug
    // register breakpoint's handler on Far Cry 4: should it come back to the
    // crosshair update on this thread, that call sends nothing.
    thread_local bool sending = false;
    if (sending) return;
    sending = true;
    reinterpret_cast<DispatchFn>(dispatch)(reinterpret_cast<void*>(to), event);
    sending = false;
    ge.sentCount.fetch_add(1, std::memory_order_relaxed);
}

// After the component's update has run, for its owner (none is a component
// with no HUD, which the update leaves alone too): `scripted` is whether its
// flag was set before the update.
void AfterEventUpdate(std::uintptr_t component, std::uintptr_t owner, bool scripted) {
    if (!owner) return;
    parts::NoteWeapon(reinterpret_cast<void*>(component));
    parts::PlaceSent(ge.sent, &SendEvent, owner, scripted ? reinterpret_cast<const float*>(component + ge.place) : nullptr);
}

std::uintptr_t __fastcall EventUpdateDetour(void* component, float dt) {
    const bool scripted = static_cast<const std::uint8_t*>(component)[ge.ev.flag] != 0;
    const std::uintptr_t r = ge.update(component, dt);
    // The update asks for the owner first thing, the same way.
    const auto c = reinterpret_cast<std::uintptr_t>(component);
    AfterEventUpdate(c, reinterpret_cast<OwnerGetFn>(ge.ev.ownerGetter)(Field<std::uintptr_t>(c + ge.ev.ownerField)), scripted);
    return r;
}

#if defined(_WIN64)
// The general registers in CONTEXT, in x86 numbering from Rax.
static_assert(offsetof(CONTEXT, Rdi) == offsetof(CONTEXT, Rax) + 7 * sizeof(DWORD64) &&
                  offsetof(CONTEXT, R15) == offsetof(CONTEXT, Rax) + 15 * sizeof(DWORD64),
              "CONTEXT's general registers are not in x86 order");

// Far Cry 4: the breakpoint on the flag's test, reached with the component
// and its owner in the registers discovery read. With the flag clear the
// update does nothing more, so the event is sent here, as after it; with it
// set, a script places the crosshair and the update sends that place itself,
// which is left as the game makes it.
void OnEventGate(CONTEXT& context) {
    const DWORD64* regs = &context.Rax;
    const auto component = static_cast<std::uintptr_t>(regs[ge.ev.component]);
    const auto owner = static_cast<std::uintptr_t>(regs[ge.ev.owner]);
    if (!component || !owner) return;
    // The zero flag the `je` is about to take: set for a clear script flag,
    // as the update's own `cmp` left it.
    constexpr DWORD kZeroFlag = 0x40;
    if (!(context.EFlags & kZeroFlag)) {
        // A script places this one's crosshair, and the update sends it: the
        // others (the carried gun beside a turret) send nothing meanwhile.
        ge.sent.scriptedAt = GetTickCount64();
        return;
    }
    AfterEventUpdate(component, owner, false);
}
#endif

}  // namespace

namespace parts {

void InstallEvent(const dunia::reticle::Site& site, bool breakpointOnly) {
    const dunia::reticle::Event& e = *site.event;
    if (e.size > dunia::reticle::kEventRoom || e.xy + 8 > dunia::reticle::kEventRoom || e.id + 8 > dunia::reticle::kEventRoom)
        throw std::runtime_error("the crosshair's event is larger than the room the hook makes for it");
    ge.ev = e;
    ge.place = site.position;
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(site.update), &module))
        throw std::runtime_error("the crosshair update is in no module");
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(module);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const std::uint8_t*>(module) + dos->e_lfanew);
    ge.moduleBegin = reinterpret_cast<std::uintptr_t>(module);
    ge.moduleEnd = ge.moduleBegin + nt->OptionalHeader.SizeOfImage;
    if (breakpointOnly) {
#if defined(_WIN64)
        if (e.component > 15 || e.owner > 15 || !e.gate) throw std::runtime_error("the crosshair update's flag test was not read");
        ::cameraunlock::hooks::hw_breakpoint::Set(1, e.gate, &OnEventGate);
        ge.byBreakpoint = true;
        log::Line("reticle: the game takes no inline hooks; a debug register breakpoint on the crosshair update's flag test sends the HUD "
                  "where the shot's line meets the drawn picture, the shot taken as far away, while no script places it");
        return;
#else
        throw std::runtime_error("a debug register breakpoint is placed in the 64-bit builds only");
#endif
    }
    cameraunlock::hooks::CreateHookOrThrow(site.update, &EventUpdateDetour, &ge.update, "the crosshair component's update");
    cameraunlock::hooks::EnableHookOrThrow(site.update, "the crosshair component's update");
    log::Line("reticle: the crosshair component's update sends the HUD where the shot's line meets the drawn picture, the shot taken as "
              "far away");
}

bool EventFormMoves() { return ge.update != nullptr || ge.byBreakpoint; }

}  // namespace parts

}  // namespace uht::duniareticle
