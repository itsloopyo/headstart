// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dev.h"

#include <Windows.h>
#include <TlHelp32.h>
#include <d3d9.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <thread>
#include <vector>
#include <string>

#include <cameraunlock/logging/file_log.h>

#include "aim_marker_overlay.h"

namespace uht::obscure::dev {
namespace {

namespace log = cameraunlock::logging;

std::wstring g_folder;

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

// A data breakpoint (DR0) on every thread but the peek's own: what touches
// four bytes, by the instruction after the access.
constexpr int kWatchSlots = 64;
std::atomic<std::uint32_t> g_watchEip[kWatchSlots];
std::atomic<std::uint32_t> g_watchHits[kWatchSlots];

LONG CALLBACK OnWatch(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP || !(e->ContextRecord->Dr6 & 1))
        return EXCEPTION_CONTINUE_SEARCH;
    const std::uint32_t eip = e->ContextRecord->Eip;
    for (int i = 0; i < kWatchSlots; ++i) {
        std::uint32_t seen = g_watchEip[i].load();
        if (seen == 0 && g_watchEip[i].compare_exchange_strong(seen, eip)) seen = eip;
        if (seen == eip) {
            ++g_watchHits[i];
            break;
        }
    }
    e->ContextRecord->Dr6 = 0;
    return EXCEPTION_CONTINUE_EXECUTION;
}

void SetWatch(std::uintptr_t address) {
    const DWORD self = GetCurrentThreadId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 t{sizeof(t)};
    for (BOOL more = Thread32First(snap, &t); more; more = Thread32Next(snap, &t)) {
        if (t.th32OwnerProcessID != GetCurrentProcessId() || t.th32ThreadID == self) continue;
        HANDLE h = OpenThread(THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME, FALSE, t.th32ThreadID);
        if (!h) continue;
        SuspendThread(h);
        CONTEXT c{};
        c.ContextFlags = CONTEXT_DEBUG_REGISTERS;
        if (GetThreadContext(h, &c)) {
            c.Dr0 = address;
            // L0, read or write, four bytes; or nothing.
            c.Dr7 = address ? (1u | (3u << 16) | (3u << 18)) : 0;
            c.Dr6 = 0;
            SetThreadContext(h, &c);
        }
        ResumeThread(h);
        CloseHandle(h);
    }
    CloseHandle(snap);
}

std::string Watch(std::uintptr_t address, unsigned ms) {
    for (int i = 0; i < kWatchSlots; ++i) g_watchEip[i] = 0, g_watchHits[i] = 0;
    void* handler = AddVectoredExceptionHandler(1, OnWatch);
    SetWatch(address);
    Sleep(ms);
    SetWatch(0);
    RemoveVectoredExceptionHandler(handler);
    std::string text;
    for (int i = 0; i < kWatchSlots && g_watchEip[i]; ++i) {
        char row[48];
        std::snprintf(row, sizeof(row), "%08X x%u\n", g_watchEip[i].load(), g_watchHits[i].load());
        text += row;
    }
    return text;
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
        while (std::getline(in, line)) {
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
            // "watch <hex address> <ms>": what reads or writes the four bytes there.
            if (unsigned ms = 0; std::sscanf(line.c_str(), "watch %x %u", &address, &ms) == 2) {
                text += Watch(address, ms);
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
        std::ofstream(g_folder + L"\\CameraUnlockPeek.txt", std::ios::trunc) << text;
        DeleteFileW(request.c_str());
    }
}

}  // namespace

void StartDevHooks(const std::wstring& dir) {
    g_folder = dir;
    std::thread(PeekLoop).detach();
    // Present is hooked once, by the aim marker's Direct3D 9 overlay, which
    // StartAimMarker has put in; frames are read there, marker drawn.
    uht::view::ReadD3D9Frames([](void* device) { SaveIfAsked(static_cast<IDirect3DDevice9*>(device)); });
    log::Line("dev: presented frames are saved on request, read in the overlay's Present after it draws");
}

}  // namespace uht::obscure::dev
