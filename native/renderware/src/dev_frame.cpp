// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dev_frame.h"

#include <Windows.h>
#include <d3d9.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <thread>
#include <utility>
#include <vector>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "dev_watch.h"
#include "rw_d3d9_reset.h"

namespace uht::rw::dev {
namespace {

namespace log = cameraunlock::logging;

constexpr int kPresentSlot = 17;
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);

std::wstring g_folder;
PresentFn g_present = nullptr;

void SaveIfAsked(IDirect3DDevice9* device) {
    const std::wstring request = g_folder + L"\\CameraUnlockFrame.request";
    if (GetFileAttributesW(request.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    DeleteFileW(request.c_str());
    IDirect3DSurface9* back = nullptr;
    IDirect3DSurface9* resolved = nullptr;
    IDirect3DSurface9* copy = nullptr;
    D3DSURFACE_DESC desc{};
    D3DLOCKED_RECT lock{};
    const bool ok =
        SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) && SUCCEEDED(back->GetDesc(&desc)) &&
        SUCCEEDED(device->CreateRenderTarget(desc.Width, desc.Height, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &resolved, nullptr)) &&
        SUCCEEDED(device->StretchRect(back, nullptr, resolved, nullptr, D3DTEXF_NONE)) &&
        SUCCEEDED(device->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &copy, nullptr)) &&
        SUCCEEDED(device->GetRenderTargetData(resolved, copy)) && SUCCEEDED(copy->LockRect(&lock, nullptr, D3DLOCK_READONLY));
    if (ok) {
        BITMAPFILEHEADER file{};
        BITMAPINFOHEADER info{};
        info.biSize = sizeof(info);
        info.biWidth = static_cast<LONG>(desc.Width);
        info.biHeight = -static_cast<LONG>(desc.Height);
        info.biPlanes = 1;
        info.biBitCount = 32;
        file.bfType = 0x4D42;
        file.bfOffBits = sizeof(file) + sizeof(info);
        file.bfSize = file.bfOffBits + desc.Width * desc.Height * 4;
        std::ofstream out(g_folder + L"\\CameraUnlockFrame.bmp", std::ios::binary);
        out.write(reinterpret_cast<const char*>(&file), sizeof(file));
        out.write(reinterpret_cast<const char*>(&info), sizeof(info));
        for (UINT row = 0; row < desc.Height; ++row) out.write(static_cast<const char*>(lock.pBits) + row * lock.Pitch, desc.Width * 4);
        copy->UnlockRect();
    }
    log::Line("dev: presented frame %s (%ux%u format %d)", ok ? "saved" : "NOT saved", desc.Width, desc.Height,
              static_cast<int>(desc.Format));
    if (copy) copy->Release();
    if (resolved) resolved->Release();
    if (back) back->Release();
}

HRESULT STDMETHODCALLTYPE Present(IDirect3DDevice9* device, const RECT* source, const RECT* destination, HWND window,
                                  const RGNDATA* dirty) {
    watch::Event(watch::kPresent, 0);
    SaveIfAsked(device);
    return g_present(device, source, destination, window, dirty);
}

using SceneFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*);
using VsConstantsFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, const float*, UINT);
constexpr int kBeginSceneSlot = 41;
constexpr int kVsConstantsSlot = 94;
SceneFn g_beginScene = nullptr;
VsConstantsFn g_vsConstants = nullptr;

HRESULT STDMETHODCALLTYPE BeginScene(IDirect3DDevice9* device) {
    watch::Event(watch::kBeginScene, 0);
    return g_beginScene(device);
}

// Only the blocks of 11 from c0: Bully's world camera upload.
HRESULT STDMETHODCALLTYPE VsConstants(IDirect3DDevice9* device, UINT start, const float* data, UINT count) {
    if (start == 0 && count == 11) watch::Event(watch::kVsConstants, static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(data)));
    return g_vsConstants(device, start, data, count);
}

using CreateDeviceFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*,
                                                   IDirect3DDevice9**);
constexpr int kCreateDeviceSlot = 16;
CreateDeviceFn g_createDevice = nullptr;

// The rig keeps the foreground away from the game, and an exclusive
// fullscreen device is lost the moment the game is not in front.
void Windowed(D3DPRESENT_PARAMETERS* pp) {
    if (!pp || pp->Windowed) return;
    pp->Windowed = TRUE;
    pp->FullScreen_RefreshRateInHz = 0;
    log::Line("dev: a %ux%u fullscreen device is made windowed", pp->BackBufferWidth, pp->BackBufferHeight);
}

bool g_windowed = false;
std::atomic<bool> g_deviceHooked{false};
void HookDevice(IDirect3DDevice9* device);

HRESULT STDMETHODCALLTYPE CreateDevice(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags,
                                       D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** device) {
    if (g_windowed) Windowed(pp);
    const HRESULT hr = g_createDevice(d3d, adapter, type, focus, flags, pp, device);
    log::Line("dev: CreateDevice %ux%u windowed %d format %d: %08X", pp->BackBufferWidth, pp->BackBufferHeight, pp->Windowed,
              static_cast<int>(pp->BackBufferFormat), static_cast<unsigned>(hr));
    if (SUCCEEDED(hr) && device && *device) HookDevice(*device);
    return hr;
}

// RwEngineSetVideoMode. A device made windowed behind RenderWare's back fails
// RwEngineStart in San Andreas; mode 0 is RenderWare's own windowed mode.
using SetVideoModeFn = int(__cdecl*)(int);
SetVideoModeFn g_setVideoMode = nullptr;

int __cdecl SetVideoModeWindowed(int mode) {
    log::Line("dev: RwEngineSetVideoMode(%d) is made mode 0, RenderWare's windowed mode", mode);
    return g_setVideoMode(0);
}

// A game that quits on its own leaves no crash behind; the stack at
// ExitProcess says which module asked.
using ExitProcessFn = void(WINAPI*)(UINT);
ExitProcessFn g_exitProcess = nullptr;

std::string StackChain();

void WINAPI ExitProcessLogged(UINT code) {
    log::Line("dev: ExitProcess(%u), from the stack:%s", code, StackChain().c_str());
    g_exitProcess(code);
}

__declspec(noinline) std::string StackChain() {
    std::string chain;
    const auto* stack = reinterpret_cast<const std::uintptr_t*>(_AddressOfReturnAddress());
    // The top of this thread's stack, from its TIB: the walk stops there.
    const auto* top = reinterpret_cast<const std::uintptr_t*>(reinterpret_cast<const NT_TIB*>(NtCurrentTeb())->StackBase);
    for (int i = 0; i < 256 && stack + i < top && chain.size() < 900; ++i) {
        HMODULE module = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCWSTR>(stack[i]), &module))
            continue;
        char name[MAX_PATH];
        const DWORD n = GetModuleFileNameA(module, name, MAX_PATH);
        const char* base = name;
        for (DWORD k = 0; k < n; ++k)
            if (name[k] == '\\') base = name + k + 1;
        char entry[96];
        std::snprintf(entry, sizeof(entry), " %s+%X", base, static_cast<unsigned>(stack[i] - reinterpret_cast<std::uintptr_t>(module)));
        chain += entry;
    }
    return chain;
}

// IDirect3D9's table, shared by every IDirect3D9 the process makes.
void* ProbeCreateDevice() {
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d) throw std::runtime_error("Direct3DCreate9 failed");
    void* const createDevice = (*reinterpret_cast<void***>(d3d))[kCreateDeviceSlot];
    d3d->Release();
    return createDevice;
}

// A device of our own on a hidden window, made through the hooked
// CreateDevice, for a backend injected after the game made its device: the
// device hooks go in on its table. Bully's device shares it (its Present,
// BeginScene and constant uploads were all seen through these hooks); a
// device that does not is logged when it comes through CreateDevice.
void ProbeDevice() {
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"UhtRwProbe";
    RegisterClassW(&wc);
    HWND window = CreateWindowW(wc.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
    if (!window) throw std::runtime_error("no window for the probe device");
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d) throw std::runtime_error("Direct3DCreate9 failed");
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferFormat = D3DFMT_UNKNOWN;
    pp.hDeviceWindow = window;
    IDirect3DDevice9* device = nullptr;
    const HRESULT hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &device);
    if (device) device->Release();
    d3d->Release();
    DestroyWindow(window);
    if (FAILED(hr)) throw std::runtime_error("the probe device was not made: " + std::to_string(static_cast<unsigned>(hr)));
}

void* g_hookedPresent = nullptr;

void HookDevice(IDirect3DDevice9* device) {
    void** const table = *reinterpret_cast<void***>(device);
    if (g_deviceHooked.exchange(true)) {
        if (table[kPresentSlot] != g_hookedPresent)
            log::Line("dev: device %p has another Present (%p) than the hooked one (%p); its frames are not seen", static_cast<void*>(device),
                      table[kPresentSlot], g_hookedPresent);
        return;
    }
    g_hookedPresent = table[kPresentSlot];
    cameraunlock::hooks::InstallHookOrThrow(table[kPresentSlot], &Present, &g_present, "IDirect3DDevice9::Present");
    d3d9_reset::Listen(device, [](IDirect3DDevice9*, D3DPRESENT_PARAMETERS* pp) {
        if (g_windowed) Windowed(pp);
    });
    cameraunlock::hooks::InstallHookOrThrow(table[kBeginSceneSlot], &BeginScene, &g_beginScene, "IDirect3DDevice9::BeginScene");
    cameraunlock::hooks::InstallHookOrThrow(table[kVsConstantsSlot], &VsConstants, &g_vsConstants, "IDirect3DDevice9::SetVertexShaderConstantF");
    log::Line("dev: the game's D3D9 device %p is hooked: presented frames are saved on request", static_cast<void*>(device));
}

// "snap c" or "snap p" copies the writable pages of the exe's image under
// that class; "diff" lists the bytes that held one value in every c snapshot
// and another in every p snapshot; "unsnap" drops them all.
struct Snapshot {
    char kind;
    std::vector<std::pair<std::uintptr_t, std::vector<std::uint8_t>>> regions;
};
std::vector<Snapshot> g_snaps;

std::string Snap(char kind) {
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const std::uintptr_t end = base + nt->OptionalHeader.SizeOfImage;
    if (g_snaps.size() == 8) throw std::runtime_error("eight snapshots are kept at most; diff, then unsnap");
    Snapshot s{kind, {}};
    std::size_t bytes = 0;
    MEMORY_BASIC_INFORMATION m{};
    for (std::uintptr_t at = base; at < end && VirtualQuery(reinterpret_cast<const void*>(at), &m, sizeof(m));
         at = reinterpret_cast<std::uintptr_t>(m.BaseAddress) + m.RegionSize) {
        if (m.State != MEM_COMMIT || !(m.Protect & (PAGE_READWRITE | PAGE_WRITECOPY)) || (m.Protect & PAGE_GUARD)) continue;
        std::vector<std::uint8_t> copy(m.RegionSize);
        SIZE_T got = 0;
        if (!ReadProcessMemory(GetCurrentProcess(), m.BaseAddress, copy.data(), copy.size(), &got) || got != copy.size())
            throw std::runtime_error("a writable image page could not be read");
        bytes += copy.size();
        s.regions.emplace_back(reinterpret_cast<std::uintptr_t>(m.BaseAddress), std::move(copy));
    }
    if (!g_snaps.empty()) {
        const auto& first = g_snaps.front().regions;
        bool same = first.size() == s.regions.size();
        for (std::size_t r = 0; same && r < first.size(); ++r)
            same = first[r].first == s.regions[r].first && first[r].second.size() == s.regions[r].second.size();
        if (!same) throw std::runtime_error("the image's writable pages changed since the first snapshot; unsnap and start again");
    }
    g_snaps.push_back(std::move(s));
    char text[96];
    std::snprintf(text, sizeof(text), "snapshot %zu (%c): %zu bytes in %zu regions\n", g_snaps.size(), kind, bytes,
                  g_snaps.back().regions.size());
    return text;
}

std::string Diff() {
    std::string out;
    int hits = 0;
    const Snapshot& first = g_snaps.front();
    for (std::size_t r = 0; r < first.regions.size(); ++r) {
        const std::size_t n = first.regions[r].second.size();
        for (std::size_t i = 0; i < n; ++i) {
            int c = -1, p = -1;
            bool steady = true;
            for (const Snapshot& s : g_snaps) {
                const int v = s.regions[r].second[i];
                int& seen = s.kind == 'c' ? c : p;
                if (seen < 0) seen = v;
                else if (seen != v) {
                    steady = false;
                    break;
                }
            }
            if (!steady || c < 0 || p < 0 || c == p) continue;
            if (++hits > 3000) continue;
            char row[48];
            std::snprintf(row, sizeof(row), "%08X c %02X p %02X\n", static_cast<unsigned>(first.regions[r].first + i), c, p);
            out += row;
        }
    }
    return std::to_string(hits) + " bytes tell the classes apart over " + std::to_string(g_snaps.size()) + " snapshots (the first 3000 listed)\n" + out;
}

// CameraUnlockPeek.request holds lines of "<hex address> <hex length>"; the
// bytes go to CameraUnlockPeek.txt, a line of "??" where a page cannot be read.
void PeekLoop() {
    const std::wstring request = g_folder + L"\\CameraUnlockPeek.request";
    for (;;) {
        Sleep(100);
        std::ifstream in(request);
        if (!in) continue;
        std::string text, line;
        std::vector<std::string> watches;
        bool sequence = false;
        while (std::getline(in, line)) {
            if (line.rfind("watch ", 0) == 0) {
                watches.push_back(line);
                continue;
            }
            if (line == "sequence") {
                sequence = true;
                continue;
            }
            if (line == "snap c" || line == "snap p") {
                try {
                    text += Snap(line[5]);
                } catch (const std::exception& e) {
                    text += std::string("snap failed: ") + e.what() + "\n";
                }
                continue;
            }
            if (line == "diff") {
                text += g_snaps.empty() ? std::string("no snapshots\n") : Diff();
                continue;
            }
            if (line == "unsnap") {
                g_snaps.clear();
                text += "snapshots dropped\n";
                continue;
            }
            unsigned address = 0, length = 0;
            // "find <hex value>": every 4-aligned place in committed, readable memory holding it.
            if (unsigned value = 0; std::sscanf(line.c_str(), "find %x", &value) == 1) {
                int hits = 0;
                MEMORY_BASIC_INFORMATION m{};
                std::vector<std::uint32_t> buffer;
                for (std::uintptr_t at = 0x10000; VirtualQuery(reinterpret_cast<const void*>(at), &m, sizeof(m)) && hits < 400;
                     at = reinterpret_cast<std::uintptr_t>(m.BaseAddress) + m.RegionSize) {
                    if (m.State != MEM_COMMIT || (m.Protect & (PAGE_GUARD | PAGE_NOACCESS | PAGE_NOCACHE | PAGE_WRITECOMBINE)) ||
                        !(m.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_WRITECOPY)))
                        continue;
                    constexpr std::size_t kChunk = 1 << 20;
                    buffer.resize(kChunk / 4);
                    const auto base = reinterpret_cast<std::uintptr_t>(m.BaseAddress);
                    for (std::size_t done = 0; done < m.RegionSize && hits < 400; done += kChunk) {
                        SIZE_T got = 0;
                        if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(base + done), buffer.data(),
                                               (std::min)(kChunk, static_cast<std::size_t>(m.RegionSize - done)), &got))
                            continue;
                        for (std::size_t i = 0; i < got / 4 && hits < 400; ++i) {
                            if (buffer[i] != value) continue;
                            char row[32];
                            std::snprintf(row, sizeof(row), "%08X\n", static_cast<unsigned>(base + done + i * 4));
                            text += row;
                            ++hits;
                        }
                    }
                }
                continue;
            }
            if (std::sscanf(line.c_str(), "%x %x", &address, &length) != 2) continue;
            for (unsigned at = address; at < address + length; at += 16) {
                char row[128];
                std::snprintf(row, sizeof(row), "%08X:", at);
                text += row;
                std::uint32_t words[4];
                SIZE_T got = 0;
                if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(at), words, sizeof(words), &got) && got == sizeof(words)) {
                    for (const std::uint32_t w : words) {
                        float f;
                        std::memcpy(&f, &w, 4);
                        std::snprintf(row, sizeof(row), " %08X(%g)", w, f);
                        text += row;
                    }
                } else {
                    text += " ??";
                }
                text += '\n';
            }
        }
        in.close();
        if (!watches.empty()) {
            try {
                text += watch::Run(watches, sequence);
            } catch (const std::exception& e) {
                text += std::string("watch failed: ") + e.what() + "\n";
            }
        }
        std::ofstream(g_folder + L"\\CameraUnlockPeek.txt", std::ios::trunc) << text;
        DeleteFileW(request.c_str());
    }
}

}  // namespace

void StartDevHooks(const std::wstring& dir) {
    g_folder = dir;
    std::thread(PeekLoop).detach();
    g_windowed = GetFileAttributesW((dir + L"\\CameraUnlockWindowed.txt").c_str()) != INVALID_FILE_ATTRIBUTES;
    // Loaded here, before the game makes its device: a D3D8 game reaches D3D9
    // through the ASI loader's d3d8to9, which loads the same d3d9.dll.
    if (!LoadLibraryW(L"d3d9.dll")) throw std::runtime_error("d3d9.dll did not load: " + std::to_string(GetLastError()));
    cameraunlock::hooks::InstallHookOrThrow(ProbeCreateDevice(), &CreateDevice, &g_createDevice, "IDirect3D9::CreateDevice");
    // "rwvideomode <hex offset of RwEngineSetVideoMode in the exe's image>" in the
    // file picks RenderWare's windowed mode instead.
    if (g_windowed) {
        std::ifstream in(dir + L"\\CameraUnlockWindowed.txt");
        std::string line;
        while (std::getline(in, line))
            if (unsigned offset = 0; std::sscanf(line.c_str(), "rwvideomode %x", &offset) == 1)
                cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)) + offset,
                                                        &SetVideoModeWindowed, &g_setVideoMode, "RwEngineSetVideoMode");
    }
    cameraunlock::hooks::InstallHookOrThrow(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "ExitProcess"),
                                            &ExitProcessLogged, &g_exitProcess, "ExitProcess");
    if (GetFileAttributesW((dir + L"\\CameraUnlockProbeDevice.txt").c_str()) != INVALID_FILE_ATTRIBUTES) ProbeDevice();
    log::Line("dev: IDirect3D9::CreateDevice hooked%s; frames are saved once the game makes its device",
              g_windowed ? ", fullscreen devices are made windowed (CameraUnlockWindowed.txt)" : "");
}

}  // namespace uht::rw::dev
