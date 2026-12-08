// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Dev builds only (UHT_DEV_INPUT), 32-bit: counts the calls of the engine
// functions listed in dunia_probe.txt beside the DLL and logs them every two
// seconds, to find which runs per frame in play and not in a menu. A line is
// `<hex RVA>` or `<hex RVA> <hex offset>,<hex offset>...`: with offsets, the
// function's last `this` (ecx) is logged with its RTTI class name, and so is
// the object each `this + offset` points to, with its first 0x80 bytes. Each
// count is a naked stub, so any calling convention is left as it was. Never in
// a release build.
#if defined(UHT_DEV_INPUT) && !defined(_WIN64)

#include <Windows.h>
#include <TlHelp32.h>

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

constexpr int kProbes = 16;
volatile long g_uhtProbeCount[kProbes];
void* volatile g_uhtProbeThis[kProbes];
void* g_uhtProbeTramp[kProbes];

#define UHT_PROBE_STUB(i)                                                        \
    __declspec(naked) static void ProbeStub##i() {                               \
        __asm { lock inc dword ptr g_uhtProbeCount[i * 4] }                       \
        __asm { mov dword ptr g_uhtProbeThis[i * 4], ecx }                        \
        __asm { jmp dword ptr g_uhtProbeTramp[i * 4] }                            \
    }
UHT_PROBE_STUB(0)
UHT_PROBE_STUB(1)
UHT_PROBE_STUB(2)
UHT_PROBE_STUB(3)
UHT_PROBE_STUB(4)
UHT_PROBE_STUB(5)
UHT_PROBE_STUB(6)
UHT_PROBE_STUB(7)
UHT_PROBE_STUB(8)
UHT_PROBE_STUB(9)
UHT_PROBE_STUB(10)
UHT_PROBE_STUB(11)
UHT_PROBE_STUB(12)
UHT_PROBE_STUB(13)
UHT_PROBE_STUB(14)
UHT_PROBE_STUB(15)

namespace uht::duniadev {
namespace {

namespace log = ::cameraunlock::logging;

bool Readable(const void* p, std::size_t n) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (!p || VirtualQuery(p, &mbi, sizeof(mbi)) != sizeof(mbi)) return false;
    if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
    return static_cast<const std::uint8_t*>(p) + n <= static_cast<const std::uint8_t*>(mbi.BaseAddress) + mbi.RegionSize;
}

// The MSVC RTTI class name of a polymorphic object: vtable[-1] is the complete
// object locator, whose +0xc is the type descriptor, whose name starts at +8.
std::string ClassOf(const void* obj) {
    if (!Readable(obj, 4)) return "?";
    const auto vt = *static_cast<const std::uintptr_t* const*>(obj);
    if (!Readable(vt - 1, 4)) return "?";
    const auto col = reinterpret_cast<const std::uint32_t*>(vt[-1]);
    if (!Readable(col, 0x10)) return "?";
    const auto td = reinterpret_cast<const char*>(col[3]);
    if (!Readable(td, 0x48)) return "?";
    std::string name(td + 8, strnlen(td + 8, 0x40));
    return name;
}

std::string Hex(const void* p, std::size_t n) {
    if (!Readable(p, n)) return "unreadable";
    std::string out;
    const auto* f = static_cast<const float*>(p);
    const auto* d = static_cast<const std::uint32_t*>(p);
    char b[48];
    for (std::size_t i = 0; i < n / 4; ++i) {
        std::snprintf(b, sizeof(b), "%s+%zx:%08x(%g)", i ? " " : "", i * 4, d[i], f[i]);
        out += b;
    }
    return out;
}

// dunia_poke.txt beside the DLL, read whenever it changes: one command a line,
// addresses in hex, `$<n>` meaning probe n's last `this`:
//   d <addr> <hex len>        log the bytes, with the RTTI class name
//   p <addr> <hex off>...     follow pointers: [[addr+off1]+off2]..., then log 0x80 bytes
//   w16|w32 <addr> <dec>      write a value; f32 <addr> <float>
//   r <hex rva> <dec>         note only (logged)
//   k16 <addr> <dec>          keep writing a 16-bit value, every millisecond
//   kc 0                      stop keeping
struct Kept {
    std::uintptr_t addr;
    std::int16_t value;
};
std::mutex g_keptLock;
std::vector<Kept> g_kept;

// A write watchpoint in debug register 2 on every thread ("ww addr", 2 bytes;
// "wc" clears it, "wl" logs the instructions that wrote, by RVA): the trap
// comes after the write, so the address logged is the instruction after it.
std::uintptr_t g_modBase = 0;
constexpr int kWriters = 32;
volatile LONG g_writerAt[kWriters];
volatile LONG g_writerCount[kWriters];
volatile LONG g_writerCaller[kWriters];
PVOID g_veh = nullptr;

LONG CALLBACK WatchHandler(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP || !(e->ContextRecord->Dr6 & 4)) return EXCEPTION_CONTINUE_SEARCH;
    const LONG at = static_cast<LONG>(e->ContextRecord->Eip);
    // The first return address on the stack that lies in the engine's code,
    // for which function called the writer.
    LONG caller = 0;
    const auto* sp = reinterpret_cast<const std::uintptr_t*>(e->ContextRecord->Esp);
    for (int i = 0; i < 64 && !caller; ++i) {
        MEMORY_BASIC_INFORMATION m{};
        if (!VirtualQuery(sp + i, &m, sizeof(m)) || m.State != MEM_COMMIT) break;
        const std::uintptr_t v = sp[i];
        if (v > g_modBase + 0x1000 && v < g_modBase + 0xe00000) caller = static_cast<LONG>(v);
    }
    for (int i = 0; i < kWriters; ++i) {
        const LONG was = InterlockedCompareExchange(&g_writerAt[i], at, 0);
        if (was == 0 || was == at) {
            InterlockedIncrement(&g_writerCount[i]);
            if (caller) InterlockedExchange(&g_writerCaller[i], caller);
            break;
        }
    }
    e->ContextRecord->Dr6 = 0;
    return EXCEPTION_CONTINUE_EXECUTION;
}

int ArmWatch(std::uintptr_t addr, bool on) {
    if (!g_veh) g_veh = AddVectoredExceptionHandler(1, WatchHandler);
    int armed = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return -1;
    THREADENTRY32 te{sizeof(te)};
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != GetCurrentProcessId() || te.th32ThreadID == GetCurrentThreadId()) continue;
        HANDLE t = OpenThread(THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME, FALSE, te.th32ThreadID);
        if (!t) continue;
        if (SuspendThread(t) != static_cast<DWORD>(-1)) {
            CONTEXT c{};
            c.ContextFlags = CONTEXT_DEBUG_REGISTERS;
            if (GetThreadContext(t, &c)) {
                c.Dr7 &= ~((0xFu << 24) | (3u << 4));
                if (on) {
                    c.Dr2 = addr;
                    c.Dr7 |= (1u << 4) | (1u << 24) | (1u << 26);
                }
                if (SetThreadContext(t, &c)) ++armed;
            }
            ResumeThread(t);
        }
        CloseHandle(t);
    }
    CloseHandle(snap);
    return armed;
}

void KeepLoop() {
    for (;;) {
        {
            std::lock_guard<std::mutex> hold(g_keptLock);
            for (const Kept& k : g_kept)
                if (Readable(reinterpret_cast<void*>(k.addr), 2)) {
                    DWORD old = 0;
                    if (!VirtualProtect(reinterpret_cast<void*>(k.addr), 2, PAGE_READWRITE, &old)) continue;
                    *reinterpret_cast<volatile std::int16_t*>(k.addr) = k.value;
                    VirtualProtect(reinterpret_cast<void*>(k.addr), 2, old, &old);
                }
        }
        Sleep(1);
    }
}

void PokeLoop(std::string file) {
    std::thread(KeepLoop).detach();
    FILETIME last{};
    for (;;) {
        Sleep(500);
        WIN32_FILE_ATTRIBUTE_DATA a{};
        if (!GetFileAttributesExA(file.c_str(), GetFileExInfoStandard, &a)) continue;
        if (CompareFileTime(&a.ftLastWriteTime, &last) == 0) continue;
        last = a.ftLastWriteTime;
        std::ifstream in(file);
        std::string line;
        while (std::getline(in, line)) {
          try {
            std::istringstream ls(line);
            std::string op, addrText;
            if (!(ls >> op >> addrText)) continue;
            std::uintptr_t addr = 0;
            if (addrText[0] == '$') {
                const int i = std::stoi(addrText.substr(1));
                addr = (i >= 0 && i < kProbes) ? reinterpret_cast<std::uintptr_t>(g_uhtProbeThis[i]) : 0;
            } else {
                addr = std::stoul(addrText, nullptr, 16);
            }
            if (op == "ww" || op == "wc") {
                if (op == "ww")
                    for (int i = 0; i < kWriters; ++i) g_writerAt[i] = g_writerCount[i] = g_writerCaller[i] = 0;
                log::Line("poke: %s %08zx on %d threads", op.c_str(), static_cast<std::size_t>(addr), ArmWatch(addr, op == "ww"));
                continue;
            }
            if (op == "wl") {
                for (int i = 0; i < kWriters && g_writerAt[i]; ++i)
                    log::Line("poke: writer after RVA %08zx x%ld, called from RVA %08zx", static_cast<std::size_t>(g_writerAt[i] - g_modBase),
                              static_cast<long>(g_writerCount[i]), g_writerCaller[i] ? static_cast<std::size_t>(g_writerCaller[i] - g_modBase) : 0);
                continue;
            }
            if (op == "kc") {
                std::lock_guard<std::mutex> hold(g_keptLock);
                g_kept.clear();
                log::Line("poke: kc");
                continue;
            }
            if (op == "k16") {
                std::string v;
                ls >> v;
                std::lock_guard<std::mutex> hold(g_keptLock);
                g_kept.push_back({addr, static_cast<std::int16_t>(std::stol(v))});
                log::Line("poke: k16 %08zx = %s", static_cast<std::size_t>(addr), v.c_str());
                continue;
            }
            if (op == "d") {
                std::string n;
                ls >> n;
                const std::size_t len = n.empty() ? 0x80 : std::stoul(n, nullptr, 16);
                for (std::size_t o = 0; o < len; o += 0x40)
                    log::Line("poke: d %08zx %s %s", static_cast<std::size_t>(addr + o), o ? "" : ClassOf(reinterpret_cast<void*>(addr)).c_str(),
                              Hex(reinterpret_cast<void*>(addr + o), 0x40).c_str());
            } else if (op == "p") {
                std::string o;
                while (ls >> o) {
                    const std::uintptr_t at = addr + std::stoul(o, nullptr, 16);
                    if (!Readable(reinterpret_cast<void*>(at), 4)) { addr = 0; break; }
                    addr = *reinterpret_cast<const std::uint32_t*>(at);
                }
                log::Line("poke: p -> %08zx %s %s", static_cast<std::size_t>(addr), ClassOf(reinterpret_cast<void*>(addr)).c_str(),
                          Hex(reinterpret_cast<void*>(addr), 0x80).c_str());
            } else if (op == "w16" || op == "w32" || op == "f32") {
                std::string v;
                ls >> v;
                const std::size_t n = op == "w16" ? 2 : 4;
                if (!Readable(reinterpret_cast<void*>(addr), n)) { log::Line("poke: %s %08zx unreadable", op.c_str(), static_cast<std::size_t>(addr)); continue; }
                DWORD old = 0;
                VirtualProtect(reinterpret_cast<void*>(addr), n, PAGE_EXECUTE_READWRITE, &old);
                if (op == "w16") *reinterpret_cast<std::int16_t*>(addr) = static_cast<std::int16_t>(std::stol(v));
                else if (op == "w32") *reinterpret_cast<std::int32_t*>(addr) = static_cast<std::int32_t>(std::stoll(v));
                else *reinterpret_cast<float*>(addr) = std::stof(v);
                VirtualProtect(reinterpret_cast<void*>(addr), n, old, &old);
                log::Line("poke: %s %08zx = %s", op.c_str(), static_cast<std::size_t>(addr), v.c_str());
            }
          } catch (const std::exception& e) {
            log::Line("poke: line \"%s\" not read: %s", line.c_str(), e.what());
          }
        }
    }
}

struct Probe {
    std::uintptr_t rva;
    std::vector<std::uint32_t> offsets;
};

}  // namespace

void StartProbe(HMODULE self, std::uintptr_t base) {
    g_modBase = base;
    namespace hooks = ::cameraunlock::hooks;
    char path[MAX_PATH]{};
    GetModuleFileNameA(self, path, MAX_PATH);
    std::string file(path);
    file = file.substr(0, file.find_last_of('\\') + 1) + "dunia_probe.txt";
    std::thread(PokeLoop, file.substr(0, file.find_last_of('\\') + 1) + "dunia_poke.txt").detach();
    std::ifstream in(file);
    if (!in) return;
    void (*stubs[kProbes])() = {ProbeStub0, ProbeStub1, ProbeStub2,  ProbeStub3,  ProbeStub4,  ProbeStub5,  ProbeStub6,  ProbeStub7,
                                ProbeStub8, ProbeStub9, ProbeStub10, ProbeStub11, ProbeStub12, ProbeStub13, ProbeStub14, ProbeStub15};
    static std::vector<Probe> probes;
    std::string line;
    auto& hm = hooks::HookManager::Instance();
    if (const auto st = hm.Initialize(); st != hooks::HookStatus::Ok && st != hooks::HookStatus::ErrorAlreadyInitialized) {
        log::Line("probe: MinHook did not initialise: %s", hooks::HookStatusToString(st));
        return;
    }
    while (std::getline(in, line) && probes.size() < kProbes) {
        std::istringstream ls(line);
        std::string rvaText, offText;
        if (!(ls >> rvaText)) continue;
        Probe p{0, {}};
        try {
            p.rva = std::stoul(rvaText, nullptr, 16);
            if (ls >> offText) {
                std::istringstream os(offText);
                std::string o;
                while (std::getline(os, o, ',')) p.offsets.push_back(std::stoul(o, nullptr, 16));
            }
        } catch (const std::exception& e) {
            log::Line("probe: line \"%s\" not read: %s", line.c_str(), e.what());
            continue;
        }
        void* target = reinterpret_cast<void*>(base + p.rva);
        const std::size_t i = probes.size();
        if (hm.CreateHook(target, reinterpret_cast<void*>(stubs[i]), &g_uhtProbeTramp[i]) != hooks::HookStatus::Ok ||
            hm.EnableHook(target) != hooks::HookStatus::Ok) {
            log::Line("probe: RVA 0x%zx not hooked", static_cast<std::size_t>(p.rva));
            continue;
        }
        probes.push_back(p);
    }
    log::Line("probe: %zu functions counted", probes.size());
    std::thread([] {
        long last[kProbes]{};
        int lines = 0;
        for (;;) {
            Sleep(2000);
            std::string out = "probe:";
            for (std::size_t i = 0; i < probes.size(); ++i) {
                const long now = g_uhtProbeCount[i];
                char b[48];
                std::snprintf(b, sizeof(b), " %zx=%ld", static_cast<std::size_t>(probes[i].rva), now - last[i]);
                out += b;
                last[i] = now;
            }
            log::Line("%s", out.c_str());
            // Objects every tenth line (20 s), so a load or a menu shows its own.
            if (lines++ % 10 != 0) continue;
            for (std::size_t i = 0; i < probes.size(); ++i) {
                if (probes[i].offsets.empty()) continue;
                const void* self = g_uhtProbeThis[i];
                if (!self) continue;
                log::Line("probe: %zx this %p %s", static_cast<std::size_t>(probes[i].rva), self, ClassOf(self).c_str());
                for (const std::uint32_t off : probes[i].offsets) {
                    const auto slot = static_cast<const std::uint8_t*>(self) + off;
                    if (!Readable(slot, 4)) continue;
                    const void* obj = *reinterpret_cast<const void* const*>(slot);
                    log::Line("probe:   +%x -> %p %s %s", off, obj, ClassOf(obj).c_str(), Hex(obj, 0x80).c_str());
                }
            }
        }
    }).detach();
}

}  // namespace uht::duniadev
#endif
