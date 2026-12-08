// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dev_census.h"

#include <Windows.h>
#include <d3d9.h>

#include <MinHook.h>

#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "mem.h"
#include "props.h"

#pragma comment(lib, "d3d9.lib")

namespace uht::mtf::dev {
namespace {

namespace log = cameraunlock::logging;

constexpr int kMaxSlots = 8192;
constexpr int kRing = 1 << 16;

struct Slot {
    const char* cls = nullptr;
    int index = 0;
    std::uintptr_t original = 0;
    volatile LONG count = 0;
    std::uint32_t lastThis = 0, lastReturn = 0;
    DWORD lastThread = 0;
};
struct Event {
    int id;  // -1 for Present
    std::uint32_t self, ret;
    DWORD thread;
    LONGLONG at;
};

Slot g_slots[kMaxSlots];
int g_slotCount = 0;
Event g_ring[kRing];
volatile LONG g_ringCount = 0;
volatile LONG g_recording = 0;
volatile LONG g_framesLeft = 0;
volatile LONG g_frames = 0;
const image::Image* g_img = nullptr;
const dti::Registry* g_reg = nullptr;
std::vector<std::string> g_names;  // storage for Slot::cls

void Push(const Event& e) {
    const LONG i = InterlockedIncrement(&g_ringCount) - 1;
    if (i < kRing) g_ring[i] = e;
}

extern "C" void __cdecl Record(int id, std::uint32_t self, std::uint32_t ret) {
    Slot& s = g_slots[id];
    InterlockedIncrement(&s.count);
    s.lastThis = self;
    s.lastReturn = ret;
    s.lastThread = GetCurrentThreadId();
    if (g_recording) {
        LARGE_INTEGER q;
        QueryPerformanceCounter(&q);
        Push({id, self, ret, s.lastThread, q.QuadPart});
    }
}

std::uint8_t* g_code = nullptr;
std::size_t g_codeUsed = 0;

// pushad; pushfd; push [ret]; push ecx; push id; call Record; add esp,12; popfd; popad; jmp [original]
void* Thunk(int id) {
    std::uint8_t* start = g_code + g_codeUsed;
    std::uint8_t* p = start;
    const auto bytes = [&](std::initializer_list<int> l) {
        for (int x : l) *p++ = static_cast<std::uint8_t>(x);
    };
    const auto dword = [&](std::uint32_t v) {
        std::memcpy(p, &v, 4);
        p += 4;
    };
    bytes({0x60, 0x9C});
    bytes({0x8B, 0x44, 0x24, 0x24, 0x50});  // the return address, above pushad (32) and pushfd (4)
    bytes({0x8B, 0x44, 0x24, 0x20, 0x50});  // the saved ecx, now 32 up
    bytes({0x68});
    dword(static_cast<std::uint32_t>(id));
    bytes({0xB8});
    dword(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&Record)));
    bytes({0xFF, 0xD0, 0x83, 0xC4, 0x0C, 0x9D, 0x61, 0xFF, 0x25});
    dword(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&g_slots[id].original)));
    g_codeUsed += ((p - start) + 15) & ~std::size_t{15};
    return start;
}

std::set<std::uintptr_t> g_patched;
std::set<std::uintptr_t> g_vtableStarts;

void Patch(const char* cls, std::uintptr_t vt, int most) {
    for (int i = 0; i < most && g_slotCount < kMaxSlots; ++i) {
        const std::uintptr_t slot = vt + 4 * i;
        // The next class's vtable starts here.
        if (i > 0 && g_vtableStarts.count(slot)) break;
        // MtObject's own slots (createProperty, getDTI) stay, for the readers.
        if (i <= g_reg->GetDtiSlot()) continue;
        std::uint32_t f = 0;
        if (!g_img->U32(slot, f) || !g_img->InCode(f)) break;
        if (!g_patched.insert(slot).second) continue;
        const int id = g_slotCount++;
        g_slots[id].cls = cls;
        g_slots[id].index = i;
        g_slots[id].original = f;
        void* t = Thunk(id);
        DWORD old;
        VirtualProtect(reinterpret_cast<void*>(slot), 4, PAGE_EXECUTE_READWRITE, &old);
        *reinterpret_cast<std::uint32_t*>(slot) = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(t));
        VirtualProtect(reinterpret_cast<void*>(slot), 4, old, &old);
    }
}

using PresentFn = HRESULT(__stdcall*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
PresentFn g_present = nullptr;

HRESULT __stdcall Present(IDirect3DDevice9* d, const RECT* a, const RECT* b, HWND h, const RGNDATA* r) {
    InterlockedIncrement(&g_frames);
    if (g_framesLeft > 0) {
        if (!g_recording) {
            g_ringCount = 0;
            g_recording = 1;
        } else if (InterlockedDecrement(&g_framesLeft) == 0) {
            g_recording = 0;
        }
    }
    if (g_recording) {
        LARGE_INTEGER q;
        QueryPerformanceCounter(&q);
        Push({-1, static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(d)), 0, GetCurrentThreadId(), q.QuadPart});
    }
    return g_present(d, a, b, h, r);
}

void HookPresent() {
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"uht_mtf_census";
    RegisterClassW(&wc);
    HWND w = CreateWindowW(L"uht_mtf_census", L"", WS_OVERLAPPED, 0, 0, 8, 8, nullptr, nullptr, wc.hInstance, nullptr);
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = w;
    IDirect3DDevice9* dev = nullptr;
    HRESULT hr = d3d ? d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_NULLREF, w, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev) : E_FAIL;
    if (FAILED(hr) && d3d) hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, w, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev);
    if (FAILED(hr)) {
        log::Line("census: no probe device (%08X), so no frame marks", static_cast<unsigned>(hr));
        if (d3d) d3d->Release();
        DestroyWindow(w);
        return;
    }
    void* present = (*reinterpret_cast<void***>(dev))[17];
    dev->Release();
    d3d->Release();
    DestroyWindow(w);
    MH_CreateHook(present, reinterpret_cast<void*>(&Present), reinterpret_cast<void**>(&g_present));
    log::Line("census: Present at %p, hook %d", present, static_cast<int>(MH_EnableHook(present)));
}

std::string ClassOf(std::uint32_t object) {
    const dti::Class* c = g_reg->OfObject(object);
    return c ? c->name : std::string();
}

void LogWords(const std::string& what, std::uint32_t at, int bytes) {
    std::vector<std::uint32_t> words(bytes / 4);
    if (!cameraunlock::memory::SafeCopy(words.data(), at, bytes)) {
        log::Line("census: words of %s %08X unreadable", what.c_str(), at);
        return;
    }
    log::Line("census: words of %s %08X", what.c_str(), at);
    for (int off = 0; off < bytes; off += 16) {
        char line[256];
        int n = std::snprintf(line, sizeof line, "  +%03X ", off);
        for (int k = 0; k < 4; ++k) n += std::snprintf(line + n, sizeof line - n, "%08X ", words[off / 4 + k]);
        n += std::snprintf(line + n, sizeof line - n, "| ");
        for (int k = 0; k < 4; ++k) {
            float f;
            std::memcpy(&f, &words[off / 4 + k], 4);
            n += std::snprintf(line + n, sizeof line - n, "%11.4g ", f);
        }
        log::Line("%s", line);
    }
}

std::wstring g_go;

DWORD WINAPI Loop(LPVOID) {
    LONG lastFrames = 0;
    for (int tick = 0;; ++tick) {
        Sleep(500);
        if (tick % 20 == 19) {
            const LONG f = g_frames;
            log::Line("census: ---- 10 s, %ld frames", f - lastFrames);
            lastFrames = f;
            for (int i = 0; i < g_slotCount; ++i) {
                Slot& s = g_slots[i];
                const LONG c = InterlockedExchange(&s.count, 0);
                if (c)
                    log::Line("census:   %-30s [%3d] %7ld this %08X %-24s from %s thread %lu fn %s", s.cls, s.index, c, s.lastThis,
                              ClassOf(s.lastThis).c_str(), g_img->Name(s.lastReturn).c_str(), s.lastThread, g_img->Name(s.original).c_str());
            }
        }
        if (GetFileAttributesW(g_go.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        DeleteFileW(g_go.c_str());
        g_framesLeft = 3;
        for (int w = 0; w < 200 && (g_framesLeft > 0 || g_recording); ++w) Sleep(20);
        g_recording = 0;
        const LONG n = g_ringCount < kRing ? g_ringCount : kRing;
        log::Line("census: ---- %ld calls over three frames", n);
        LARGE_INTEGER fq;
        QueryPerformanceFrequency(&fq);
        const LONGLONG t0 = n ? g_ring[0].at : 0;
        std::set<std::uint32_t> objects;
        for (LONG i = 0; i < n; ++i) {
            const Event& e = g_ring[i];
            const double us = static_cast<double>(e.at - t0) * 1e6 / static_cast<double>(fq.QuadPart);
            if (e.id < 0) {
                log::Line("census: %9.0f us PRESENT thread %lu", us, e.thread);
                continue;
            }
            const Slot& s = g_slots[e.id];
            const std::string cls = ClassOf(e.self);
            log::Line("census: %9.0f us %-28s [%3d] this %08X %-24s from %s thread %lu", us, s.cls, s.index, e.self, cls.c_str(),
                      g_img->Name(e.ret).c_str(), e.thread);
            if (!cls.empty()) objects.insert(e.self);
        }
        for (std::uint32_t o : objects) LogWords(ClassOf(o), o, 0x200);
    }
}

}  // namespace

void StartCensus(const std::wstring& dir, const image::Image& img, const dti::Registry& reg) {
    g_img = &img;
    g_reg = &reg;
    g_go = dir + L"\\census.go";
    // The classes our registry walk found, for choosing a profile's paths.
    if (FILE* f = _wfopen((dir + L"\\classes.txt").c_str(), L"w")) {
        for (const auto& [d, c] : reg.All()) {
            const dti::Class* parent = c.parent ? reg.At(c.parent) : nullptr;
            std::fprintf(f, "%s\t%s\t0x%X\t%zu\n", c.name.c_str(), parent ? parent->name.c_str() : "-", c.size, c.vtables.size());
            // The fields the class's own createProperty registers.
            const dti::PropertySchema& schema = reg.Properties();
            std::uint32_t fn = 0;
            if (c.vtables.empty() || !img.U32(c.vtables[0] + 4 * schema.slot, fn) || !img.InCode(fn)) continue;
            if (parent && !parent->vtables.empty()) {
                std::uint32_t inherited = 0;
                if (img.U32(parent->vtables[0] + 4 * schema.slot, inherited) && inherited == fn) continue;
            }
            for (const auto& [name, field] : props::Read(img, fn, schema))
                std::fprintf(f, "\t.%s\t+0x%X\ttype 0x%X\n", name.c_str(), field.offset, field.code);
        }
        std::fclose(f);
    }
    // Anti-cheat evidence in the running image: Steam's VAC strings.
    for (const char* needle : {"VacKickMember", "VAC Secured", "VAC:"}) {
        std::vector<int> bytes(needle, needle + std::strlen(needle));
        std::size_t hits = 0;
        for (const auto* ranges : {&img.ReadOnly(), &img.Writable(), &img.Code()})
            for (const image::Range& r : *ranges) hits += image::Find(r, bytes).size();
        log::Line("census: \"%s\" found %zu times in the image", needle, hits);
    }
    // The call counts (vtable patches and a Present hook) only when census.calls is there too.
    if (GetFileAttributesW((dir + L"\\census.calls").c_str()) == INVALID_FILE_ATTRIBUTES) return;
    for (const auto& [d, c] : reg.All())
        for (std::uintptr_t vt : c.vtables) g_vtableStarts.insert(vt);
    const dti::Class* camera = reg.Named("uCamera");
    const std::set<std::string> systems{"sCamera", "sMain", "sRender", "sUnit", "sBioCamera", "uPlayer", "sCamera::Viewport"};
    g_names.reserve(reg.Count());
    g_code = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 4 << 20, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    for (const auto& [d, c] : reg.All()) {
        const bool cam = camera && reg.DerivesFrom(d, camera->dti);
        if (!cam && !systems.count(c.name)) continue;
        g_names.push_back(c.name);
        for (std::uintptr_t vt : c.vtables) {
            log::Line("census: class %-32s vtable %s", c.name.c_str(), img.Name(vt).c_str());
            Patch(g_names.back().c_str(), vt, c.name == "uPlayer" ? 96 : 160);
        }
    }
    log::Line("census: %d vtable slots counted", g_slotCount);
    HookPresent();
    if (HANDLE t = CreateThread(nullptr, 0, Loop, nullptr, 0, nullptr)) CloseHandle(t);
}

}  // namespace uht::mtf::dev
