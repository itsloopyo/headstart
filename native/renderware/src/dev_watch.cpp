// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dev_watch.h"

#include <Windows.h>
#include <TlHelp32.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>

namespace uht::rw::dev::watch {
namespace {

struct Record {
    std::uint32_t kind;  // 0-3 the breakpoint, or an event
    std::uint32_t at;    // the instruction after the access, or the event's detail
    std::uint32_t frame;
    std::uint32_t thread;
    std::uint32_t ecx, esi, edi;
    std::uint32_t rets[6];
};

constexpr std::uint32_t kCapacity = 16384;
Record g_records[kCapacity];
std::atomic<std::uint32_t> g_count{0};
std::atomic<bool> g_recording{false};
std::atomic<std::uint32_t> g_frame{0};
std::atomic<std::uint32_t> g_armed{0};
std::uintptr_t g_imageBase = 0, g_imageEnd = 0;

void Image() {
    if (g_imageBase) return;
    g_imageBase = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_imageBase);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(g_imageBase + dos->e_lfanew);
    g_imageEnd = g_imageBase + nt->OptionalHeader.SizeOfImage;
}

Record* Next() {
    const std::uint32_t i = g_count.fetch_add(1);
    return i < kCapacity ? &g_records[i] : nullptr;
}

LONG CALLBACK Handler(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT* c = e->ContextRecord;
    // BS (0x4000): a trap-flag step, someone else's.
    const std::uint32_t hit = static_cast<std::uint32_t>(c->Dr6) & g_armed.load() & 0xF;
    if (!hit || (c->Dr6 & 0x4000)) return EXCEPTION_CONTINUE_SEARCH;
    c->Dr6 = 0;
    if (!g_recording.load()) return EXCEPTION_CONTINUE_EXECUTION;
    Record* r = Next();
    if (!r) return EXCEPTION_CONTINUE_EXECUTION;
    unsigned long slot = 0;
    _BitScanForward(&slot, hit);
    r->kind = slot;
    r->at = c->Eip;
    r->frame = g_frame.load();
    r->thread = GetCurrentThreadId();
    r->ecx = c->Ecx, r->esi = c->Esi, r->edi = c->Edi;
    std::fill(std::begin(r->rets), std::end(r->rets), 0u);
    const auto* stack = reinterpret_cast<const std::uint32_t*>(c->Esp);
    const auto* top = reinterpret_cast<const std::uint32_t*>(reinterpret_cast<const NT_TIB*>(NtCurrentTeb())->StackBase);
    int n = 0;
    for (int i = 0; i < 128 && stack + i < top && n < 6; ++i)
        if (stack[i] > g_imageBase + 0x1000 && stack[i] < g_imageEnd) r->rets[n++] = stack[i];
    return EXCEPTION_CONTINUE_EXECUTION;
}

struct Watch {
    std::uint32_t address = 0, length = 4;
    bool reads = false;
    unsigned ms = 0;
};

// Sets (or with an empty list clears) the debug registers on every thread
// but this one; returns how many threads took them, and counts the rest in
// `failed`.
int Arm(const std::vector<Watch>& watches, int& failed) {
    int armed = 0;
    failed = 0;
    std::uint32_t dr7 = 0;
    for (std::size_t i = 0; i < watches.size(); ++i) {
        const Watch& w = watches[i];
        const std::uint32_t len = w.length == 1 ? 0u : w.length == 2 ? 1u : 3u;
        dr7 |= 1u << (2 * i);
        dr7 |= (w.reads ? 3u : 1u) << (16 + 4 * i);
        dr7 |= len << (18 + 4 * i);
    }
    g_armed.store(watches.empty() ? g_armed.load() : static_cast<std::uint32_t>((1u << watches.size()) - 1));
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) throw std::runtime_error("no thread snapshot");
    THREADENTRY32 te{sizeof(te)};
    const DWORD pid = GetCurrentProcessId(), self = GetCurrentThreadId();
    for (BOOL more = Thread32First(snap, &te); more; more = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid || te.th32ThreadID == self) continue;
        HANDLE t = OpenThread(THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME, FALSE, te.th32ThreadID);
        if (!t) {
            ++failed;
            continue;
        }
        bool ok = false;
        if (SuspendThread(t) != static_cast<DWORD>(-1)) {
            CONTEXT c{};
            c.ContextFlags = CONTEXT_DEBUG_REGISTERS;
            if (GetThreadContext(t, &c)) {
                c.Dr0 = watches.size() > 0 ? watches[0].address : 0;
                c.Dr1 = watches.size() > 1 ? watches[1].address : 0;
                c.Dr2 = watches.size() > 2 ? watches[2].address : 0;
                c.Dr3 = watches.size() > 3 ? watches[3].address : 0;
                c.Dr7 = dr7;
                c.Dr6 = 0;
                ok = SetThreadContext(t, &c) != FALSE;
            }
            ResumeThread(t);
        }
        CloseHandle(t);
        ok ? ++armed : ++failed;
    }
    CloseHandle(snap);
    return armed;
}

std::string Where(std::uint32_t a) {
    char text[32];
    if (a >= g_imageBase && a < g_imageEnd) std::snprintf(text, sizeof(text), "exe+%X", static_cast<unsigned>(a - g_imageBase));
    else std::snprintf(text, sizeof(text), "%08X", a);
    return text;
}

// The target of the direct call (E8 rel32) a return address returns from;
// nothing for any other call.
std::string CallBefore(std::uint32_t ret) {
    unsigned char code[5];
    SIZE_T got = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(ret - 5), code, 5, &got) || got != 5) return "";
    if (code[0] != 0xE8) return "";
    std::int32_t rel;
    std::memcpy(&rel, code + 1, 4);
    return "<" + Where(ret + rel) + ">";
}

std::string Describe(const Record& r) {
    std::string s = Where(r.at);
    char text[96];
    std::snprintf(text, sizeof(text), " ecx %08X esi %08X edi %08X thread %u <-", r.ecx, r.esi, r.edi, r.thread);
    s += text;
    for (const std::uint32_t ret : r.rets)
        if (ret) s += " " + Where(ret) + CallBefore(ret);
    return s;
}

}  // namespace

void Event(int kind, unsigned detail) {
    if (kind == kPresent) g_frame.fetch_add(1);
    if (!g_recording.load()) return;
    if (Record* r = Next()) {
        *r = {};
        r->kind = static_cast<std::uint32_t>(kind);
        r->at = detail;
        r->frame = g_frame.load();
        r->thread = GetCurrentThreadId();
    }
}

std::string Run(const std::vector<std::string>& lines, bool sequence) {
    Image();
    static PVOID handler = AddVectoredExceptionHandler(1, Handler);
    if (!handler) throw std::runtime_error("no vectored exception handler");
    std::vector<Watch> watches;
    unsigned ms = 0;
    for (const std::string& line : lines) {
        Watch w;
        char mode[8] = {};
        if (std::sscanf(line.c_str(), "watch %x %u %7s %u", &w.address, &w.length, mode, &w.ms) != 4)
            throw std::runtime_error("'" + line + "' is not 'watch <hex address> <1|2|4> <w|rw> <ms>'");
        if (w.length != 1 && w.length != 2 && w.length != 4) throw std::runtime_error("a watch is 1, 2 or 4 bytes long");
        if (w.address % w.length) throw std::runtime_error("a watch's address must be aligned to its length");
        const std::string m = mode;
        if (m != "w" && m != "rw") throw std::runtime_error("a watch's mode is w or rw, not " + m);
        w.reads = m == "rw";
        ms = (std::max)(ms, w.ms);
        if (watches.size() == 4) throw std::runtime_error("the debug registers hold four watches at most");
        watches.push_back(w);
    }
    if (watches.empty()) return "no watch lines\n";
    g_count.store(0);
    g_recording.store(true);
    int failed = 0;
    const int armed = Arm(watches, failed);
    Sleep(ms);
    g_recording.store(false);
    int unarmFailed = 0;
    Arm({}, unarmFailed);
    const std::uint32_t n = (std::min)(g_count.load(), kCapacity);

    std::string out;
    char text[160];
    std::snprintf(text, sizeof(text), "%u records over %u ms%s; %d threads armed, %d not, %d not cleared after\n", n, ms,
                  g_count.load() > kCapacity ? " (capacity reached)" : "", armed, failed, unarmFailed);
    out += text;
    for (std::size_t slot = 0; slot < watches.size(); ++slot) {
        std::snprintf(text, sizeof(text), "== watch %zu: %08X len %u %s\n", slot, watches[slot].address, watches[slot].length,
                      watches[slot].reads ? "rw" : "w");
        out += text;
        struct Seen {
            std::uint32_t count = 0, first = 0, last = 0, frames = 0, lastFrame = ~0u;
            const Record* sample = nullptr;
        };
        std::map<std::uint32_t, Seen> byAt;
        for (std::uint32_t i = 0; i < n; ++i) {
            const Record& r = g_records[i];
            if (r.kind != slot) continue;
            Seen& s = byAt[r.at];
            if (!s.sample) s.sample = &r, s.first = r.frame;
            ++s.count;
            s.last = r.frame;
            if (r.frame != s.lastFrame) ++s.frames, s.lastFrame = r.frame;
        }
        for (const auto& [at, s] : byAt) {
            std::snprintf(text, sizeof(text), "%6u hits in %u frames (%u-%u): ", s.count, s.frames, s.first, s.last);
            out += text + Describe(*s.sample) + "\n";
        }
    }
    if (sequence && n) {
        const std::uint32_t mid = g_records[n / 2].frame;
        out += "== sequence, frames " + std::to_string(mid) + "-" + std::to_string(mid + 1) + "\n";
        std::uint32_t lastAt = 0, lastKind = ~0u, repeat = 0;
        for (std::uint32_t i = 0; i < n; ++i) {
            const Record& r = g_records[i];
            if (r.frame < mid || r.frame > mid + 1) continue;
            if (r.kind == lastKind && r.at == lastAt) {
                ++repeat;
                continue;
            }
            if (repeat) out += "   (x" + std::to_string(repeat + 1) + ")\n";
            repeat = 0;
            lastKind = r.kind, lastAt = r.at;
            if (r.kind == kPresent) std::snprintf(text, sizeof(text), "f%u Present\n", r.frame);
            else if (r.kind == kBeginScene) std::snprintf(text, sizeof(text), "f%u BeginScene\n", r.frame);
            else if (r.kind == kVsConstants)
                std::snprintf(text, sizeof(text), "f%u VS constants c0 x11 from %08X\n", r.frame, r.at);
            else std::snprintf(text, sizeof(text), "f%u w%u %s thread %u\n", r.frame, r.kind, Where(r.at).c_str(), r.thread);
            out += text;
        }
        if (repeat) out += "   (x" + std::to_string(repeat + 1) + ")\n";
    }
    return out;
}

}  // namespace uht::rw::dev::watch
