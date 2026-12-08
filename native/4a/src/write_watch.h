// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

// Dev builds only: names the code that writes four bytes of the game's memory.
// A hardware write breakpoint (DR0) on every thread and a vectored handler in
// this process, since a debugger attached from outside never hears of the hits
// on the original Metro Exodus (2026-11-02: an external DR0 watch saw nothing,
// and the game later died of the single step it left armed). Ported from
// metro-exodus-enhanced-edition-headtracking src/torch_watch.cpp.

#include <Windows.h>
#include <tlhelp32.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>

#include <cameraunlock/logging/file_log.h>

namespace uht::four_a::write_watch {

struct Hit {
    std::uint64_t rip = 0;
    std::uint64_t regs[16] = {};  // rax rcx rdx rbx rsp rbp rsi rdi r8..r15
    std::uint64_t stack[24] = {};
    std::uint32_t count = 0;
};

inline constexpr int kMaxHits = 6;
inline Hit g_hits[kMaxHits];
inline std::atomic<int> g_used{0};
inline std::atomic<std::uint32_t> g_total{0};
inline std::uintptr_t g_selfBase = 0, g_selfEnd = 0;

inline LONG CALLBACK OnSingleStep(EXCEPTION_POINTERS* info) {
    if (info->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT& c = *info->ContextRecord;
    if (!(c.Dr6 & 1)) return EXCEPTION_CONTINUE_SEARCH;
    c.Dr6 = 0;
    if (c.Rip >= g_selfBase && c.Rip < g_selfEnd) return EXCEPTION_CONTINUE_EXECUTION;
    if (g_total.fetch_add(1) >= 400) {
        c.Dr0 = 0;
        c.Dr7 &= ~0xF0003ULL;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    int slot = g_used.load();
    for (int i = 0; i < slot; ++i)
        if (g_hits[i].rip == c.Rip) {
            ++g_hits[i].count;
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    do {
        if (slot >= kMaxHits) return EXCEPTION_CONTINUE_EXECUTION;
    } while (!g_used.compare_exchange_weak(slot, slot + 1));
    Hit& h = g_hits[slot];
    const std::uint64_t r[16] = {c.Rax, c.Rcx, c.Rdx, c.Rbx, c.Rsp, c.Rbp, c.Rsi, c.Rdi, c.R8, c.R9, c.R10, c.R11, c.R12, c.R13, c.R14, c.R15};
    for (int i = 0; i < 16; ++i) h.regs[i] = r[i];
    const auto* sp = reinterpret_cast<const std::uint64_t*>(c.Rsp);
    for (int i = 0; i < 24; ++i) h.stack[i] = sp[i];
    h.count = 1;
    h.rip = c.Rip;
    return EXCEPTION_CONTINUE_EXECUTION;
}

// Arms DR0 for writes of four bytes at `address` on every thread but this one,
// with the hits counted afresh.
inline int Arm(std::uintptr_t address) {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&OnSingleStep), &self);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(self);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(reinterpret_cast<const std::uint8_t*>(self) + dos->e_lfanew);
    g_selfBase = reinterpret_cast<std::uintptr_t>(self);
    g_selfEnd = g_selfBase + nt->OptionalHeader.SizeOfImage;
    // One handler for the process however often the watch is armed again.
    static PVOID handler = AddVectoredExceptionHandler(1, OnSingleStep);
    if (!handler) return -1;
    // A new watch counts from nothing: the old one's hits were logged.
    for (Hit& h : g_hits) h = Hit{};
    g_used.store(0);
    g_total.store(0);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 te{};
    te.dwSize = sizeof(te);
    int armed = 0;
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != GetCurrentProcessId() || te.th32ThreadID == GetCurrentThreadId()) continue;
        HANDLE th = OpenThread(THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME, FALSE, te.th32ThreadID);
        if (!th) continue;
        if (SuspendThread(th) != static_cast<DWORD>(-1)) {
            CONTEXT ctx{};
            ctx.ContextFlags = CONTEXT_DEBUG_REGISTERS;
            if (GetThreadContext(th, &ctx)) {
                ctx.Dr0 = address;
                ctx.Dr7 = (ctx.Dr7 & ~0xF0003ULL) | 1 | (1ULL << 16) | (3ULL << 18);
                if (SetThreadContext(th, &ctx)) ++armed;
            }
            ResumeThread(th);
        }
        CloseHandle(th);
    }
    CloseHandle(snap);
    return armed;
}

inline std::uintptr_t g_armAt = 0;

// Arms the watch on `address` from a thread of its own, since Arm suspends
// every thread but the one it runs on, the caller's too.
inline void ArmFromOwnThread(std::uintptr_t address) {
    namespace log = ::cameraunlock::logging;
    g_armAt = address;
    if (const HANDLE arming = CreateThread(nullptr, 0, [](LPVOID) -> DWORD {
            log::Line("watch: DR0 on %p, armed on %d threads", reinterpret_cast<void*>(g_armAt), Arm(g_armAt));
            return 0;
        }, nullptr, 0, nullptr))
        CloseHandle(arming);
    else log::Line("watch: the arming thread did not start (error %lu)", GetLastError());
}

// Logs what the watch saw: each writer as an offset into the game's image at
// `base`, and the game's code on its stack. `object` names what was watched.
inline void LogHits(std::uintptr_t base, std::uintptr_t object) {
    namespace log = ::cameraunlock::logging;
    log::Line("watch: %u writes seen", g_total.load());
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const std::uintptr_t imageEnd = base + reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew)->OptionalHeader.SizeOfImage;
    for (int i = 0; i < g_used.load(); ++i) {
        const Hit& h = g_hits[i];
        std::string stack;
        char b[40];
        for (const std::uint64_t v : h.stack)
            if (v >= base && v < imageEnd) std::snprintf(b, sizeof(b), " +0x%llX", v - base), stack += b;
        log::Line("watch: written just before +0x%llX (%u times), object %p; rax %llX rcx %llX rdx %llX rbx %llX rsp %llX rbp %llX rsi %llX rdi %llX r8 %llX r9 %llX r12 %llX r13 %llX r14 %llX r15 %llX; code on the stack:%s",
                  h.rip - base, h.count, reinterpret_cast<void*>(object), h.regs[0], h.regs[1], h.regs[2], h.regs[3], h.regs[4], h.regs[5], h.regs[6], h.regs[7],
                  h.regs[8], h.regs[9], h.regs[12], h.regs[13], h.regs[14], h.regs[15], stack.c_str());
    }
}

}  // namespace uht::four_a::write_watch
