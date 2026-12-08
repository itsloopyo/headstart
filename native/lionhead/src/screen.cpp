// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "screen.h"

#include <Windows.h>
#include <d3d.h>
#include <ddraw.h>

#include <intrin.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "screen_fit.h"

namespace uht::lionhead::screen {
namespace {

namespace log = ::cameraunlock::logging;

using FlipFn = std::uintptr_t(__fastcall*)(void* self, void* edx, int clear);
using SetModeFn = std::uintptr_t(__fastcall*)(void* self, void* edx, std::uint32_t width, std::uint32_t height, std::uint32_t depth);
using SetSizeFn = void(__fastcall*)(int width, int height);
using SetFovFn = void(__stdcall*)(float horizontal);
using PictureFn = std::uintptr_t(__fastcall*)(const std::uint32_t* picture, void* edx, std::uint32_t colour, int x, int y, int width, int height,
                                              int a, int b);
using IconFn = void(__cdecl*)(int which, float* from, float* to);
using TextRectFn = std::uintptr_t(__fastcall*)(char* self, void* edx, int* rect);
using SeaMakeFn = void(__fastcall*)(int height);
using VoidFn = void(__cdecl*)();
using RemakeFn = std::uintptr_t(__cdecl*)(int lost);
using MemberFn = std::uintptr_t(__fastcall*)(void* self, void* edx);

FlipFn g_flip = nullptr;
SetFovFn g_setFov = nullptr;
PictureFn g_picture = nullptr;
IconFn g_icon = nullptr;
TextRectFn g_textRect = nullptr;

struct State {
    found::Display d;
    bool tried = false, worldDrawn = false;
    double wide = 1;
    // The share of the width the picture between a cinematic's bars is high,
    // and what dragging the camera divides by the width, read by the game's
    // code in place of its own constants.
    float barShare = kBarShare, drag = kDrag;
    // What holds a cinematic's text, as last updated, and how much taller the
    // text has to be than it was made if it is from before the switch.
    char* textHolder = nullptr;
    float textGrowth = 1;
    // The last two FOVs handed to the game that were widened.
    float widened[2]{};
};
State* s = nullptr;

struct Size {
    int width = 0, height = 0;
    bool operator==(const Size&) const = default;
};

template <class T>
T& At(std::uintptr_t at) {
    return *reinterpret_cast<T*>(at);
}

Size Current() {
    return {At<std::uint16_t>(s->d.screen + found::Display::kWidth), At<std::uint16_t>(s->d.screen + found::Display::kHeight)};
}

IDirectDraw7* Draw() { return At<IDirectDraw7*>(s->d.screen + found::Display::kDirectDraw); }

// The desktop's own mode in pixels: the one saved for the display, which
// neither the mode a fullscreen game has set nor Windows' scaling changes.
Size Desktop() {
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (!EnumDisplaySettingsW(nullptr, ENUM_REGISTRY_SETTINGS, &mode)) throw std::runtime_error("Windows did not give the desktop's display mode");
    return {static_cast<int>(mode.dmPelsWidth), static_cast<int>(mode.dmPelsHeight)};
}

struct ModeQuery {
    DWORD depth;
    std::vector<Size> sizes;
};

HRESULT CALLBACK NoteMode(DDSURFACEDESC2* mode, void* context) {
    auto& query = *static_cast<ModeQuery*>(context);
    if (mode->ddpfPixelFormat.dwRGBBitCount == query.depth) query.sizes.push_back({static_cast<int>(mode->dwWidth), static_cast<int>(mode->dwHeight)});
    return DDENUMRET_OK;
}

HRESULT CALLBACK NoteDepthFormat(DDPIXELFORMAT* format, void* context) {
    auto& kept = *static_cast<DDPIXELFORMAT*>(context);
    if (!(format->dwFlags & DDPF_ZBUFFER)) return D3DENUMRET_OK;
    kept = *format;
    return D3DENUMRET_CANCEL;
}

template <class T>
struct Com {
    T* p = nullptr;
    ~Com() {
        if (p) p->Release();
    }
};

// Whether Direct3D makes a device that draws to a surface of this size. The
// game's mode switch does not check that its own was made, and Windows'
// Direct3D 7 refuses one over 2048 pixels unless that limit has been lifted.
HRESULT TryDevice(const Size& size) {
    IDirectDraw7* draw = Draw();
    Com<IDirect3D7> d3d;
    HRESULT hr = draw->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d.p));
    if (FAILED(hr)) return hr;
    DDSURFACEDESC2 desc{};
    desc.dwSize = sizeof(desc);
    desc.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    desc.dwWidth = static_cast<DWORD>(size.width);
    desc.dwHeight = static_cast<DWORD>(size.height);
    desc.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
    Com<IDirectDrawSurface7> target, depth;
    hr = draw->CreateSurface(&desc, &target.p, nullptr);
    if (FAILED(hr)) return hr;
    DDPIXELFORMAT format{};
    hr = d3d.p->EnumZBufferFormats(IID_IDirect3DHALDevice, NoteDepthFormat, &format);
    if (FAILED(hr)) return hr;
    desc.dwFlags |= DDSD_PIXELFORMAT;
    desc.ddpfPixelFormat = format;
    desc.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | DDSCAPS_VIDEOMEMORY;
    hr = draw->CreateSurface(&desc, &depth.p, nullptr);
    if (FAILED(hr)) return hr;
    hr = target.p->AddAttachedSurface(depth.p);
    if (FAILED(hr)) return hr;
    Com<IDirect3DDevice7> device;
    return d3d.p->CreateDevice(IID_IDirect3DHALDevice, target.p, &device.p);
}

// The largest size of the desktop's shape the display offers and Direct3D can
// draw to; the game's own when there is none.
Size Choose(const Size& desktop, const Size& current) {
    ModeQuery query{At<std::uint8_t>(s->d.screen + found::Display::kDepth), {}};
    const HRESULT listed = Draw()->EnumDisplayModes(0, nullptr, &query, NoteMode);
    if (FAILED(listed)) {
        log::Line("screen: DirectDraw did not list the display's modes (%08lX), so the game stays at %d x %d", listed, current.width, current.height);
        return current;
    }
    std::vector<Size>& sizes = query.sizes;
    std::erase_if(sizes, [&](const Size& z) {
        return z.width > desktop.width || z.height > desktop.height || !SameShape(z.width, z.height, desktop.width, desktop.height);
    });
    std::sort(sizes.begin(), sizes.end(), [](const Size& a, const Size& b) { return a.width > b.width; });
    sizes.erase(std::unique(sizes.begin(), sizes.end()), sizes.end());
    for (const Size& z : sizes) {
        if (z == current) return z;
        const HRESULT hr = TryDevice(z);
        if (SUCCEEDED(hr)) return z;
        log::Line("screen: Direct3D cannot draw at %d x %d (%08lX)%s", z.width, z.height, hr,
                  std::max(z.width, z.height) > 2048 ? "; Windows' Direct3D 7 stops at 2048 unless the game's folder has a d3dim700.dll that lifts it" : "");
    }
    log::Line("screen: no mode of the desktop's shape (%d x %d) can be drawn to, so the game stays at %d x %d", desktop.width, desktop.height,
              current.width, current.height);
    return current;
}

// Points an instruction's float operand at `value`.
void PointAt(std::uintptr_t at, const float& value) {
    const auto operand = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&value));
    DWORD was = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(at), sizeof(operand), PAGE_EXECUTE_READWRITE, &was))
        throw std::runtime_error("the game's code that lays out the screen cannot be written");
    std::memcpy(reinterpret_cast<void*>(at), &operand, sizeof(operand));
    VirtualProtect(reinterpret_cast<void*>(at), sizeof(operand), was, &was);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(at), sizeof(operand));
}

// The view and what is laid out by the screen's size, for a screen of `size`
// and a view `wide` times the game's own.
void Lay(const Size& size, double wide) {
    s->wide = wide;
    s->barShare = BarShare(size.width, size.height);
    s->drag = static_cast<float>(kDrag * wide);
    // Sets the FOV too, through SetFov.
    reinterpret_cast<SetSizeFn>(s->d.setSize)(size.width, size.height);
    // The sea's strip is made once, for the height and right edge the screen
    // had then, and a taller screen's sea runs past its end.
    reinterpret_cast<VoidFn>(s->d.seaFree)();
    reinterpret_cast<SeaMakeFn>(s->d.seaMake)(size.height);
}

// The calls the game's own switch between a window and the full screen makes, in its order.
void SwitchMode(const Size& size) {
    void* screen = reinterpret_cast<void*>(s->d.screen);
    auto* lock = reinterpret_cast<CRITICAL_SECTION*>(s->d.spriteLock);
    reinterpret_cast<VoidFn>(s->d.dropSprites)();
    reinterpret_cast<SetModeFn>(s->d.setMode)(screen, nullptr, static_cast<std::uint32_t>(size.width), static_cast<std::uint32_t>(size.height),
                                              At<std::uint8_t>(s->d.screen + found::Display::kDepth));
    EnterCriticalSection(lock);
    reinterpret_cast<RemakeFn>(s->d.remakeSprites)(1);
    LeaveCriticalSection(lock);
    reinterpret_cast<MemberFn>(s->d.placeScreen)(screen, nullptr);
}

void Fit() {
    const Size was = Current();
    const bool windowed = At<int>(s->d.screen + found::Display::kWindowed) != 0;
    const Size desktop = Desktop();
    const Size size = windowed ? was : Choose(desktop, was);
    const double wide = WideOf(was.width, was.height, size.width, size.height);
    log::Line("screen: the desktop is %d x %d and the game %s at %d x %d", desktop.width, desktop.height, windowed ? "is in a window" : "has the screen",
              was.width, was.height);
    if (size != was && At<int>(s->d.hardwareTnl)) {
        log::Line("screen: the game keeps its models on the graphics card, where a switch would lose them, so it stays at %d x %d", was.width, was.height);
        return;
    }
    if (wide > 1 || size != was) {
        for (const std::uintptr_t at : s->d.barOperands) PointAt(at, s->barShare);
        PointAt(s->d.dragOperand, s->drag);
    }
    if (size == was) {
        if (wide > 1) Lay(size, wide);
        log::Line("screen: left at %d x %d, the view %.2f times as wide as the game's", size.width, size.height, wide);
        return;
    }
    log::Line("screen: switching the game to %d x %d", size.width, size.height);
    Lay(size, wide);
    SwitchMode(size);
    const int seen = GetSystemMetrics(SM_CXSCREEN);
    if (seen != size.width) {
        // Windows gives a game it scales a smaller screen, and the mouse's place on that one.
        log::Line("screen: Windows shows the game a screen %d wide, not %d, so the hand could not reach all of it; going back to %d x %d "
                  "(Windows' display scaling does this: set runblack.exe's high DPI scaling to Application in its Compatibility properties)",
                  seen, size.width, was.width, was.height);
        Lay(was, 1);
        SwitchMode(was);
        return;
    }
    s->textGrowth = static_cast<float>(size.height) / static_cast<float>(was.height);
    log::Line("screen: the game is at %d x %d, the view %.2f times as wide as at %d x %d", size.width, size.height, wide, was.width, was.height);
}

// The switch is made where the game makes its own, after a flip, and only
// after one that ended a frame of the land: the loading screens and videos
// flip too, halfway through work of their own.
std::uintptr_t __fastcall Flip(void* self, void* edx, int clear) {
    const std::uintptr_t r = g_flip(self, edx, clear);
    if (s->tried || !s->worldDrawn) return r;
    s->tried = true;
    try {
        Fit();
    } catch (const std::exception& e) {
        log::Line("screen: the game's screen is left as it is: %s", e.what());
    }
    return r;
}

// The game's FOV is the width's, whatever the screen's shape. The temple keeps
// the FOV it finds and hands it back when it is left, already widened.
void __stdcall SetFov(float horizontal) {
    if (s->wide == 1 || horizontal == s->widened[0] || horizontal == s->widened[1]) return g_setFov(horizontal);
    const float wide = WidenFov(horizontal, s->wide);
    if (wide != s->widened[0] && wide != s->widened[1]) {
        s->widened[1] = s->widened[0];
        s->widened[0] = wide;
    }
    g_setFov(wide);
}

// A picture or a video frame, which the game stretches over the place it is given.
std::uintptr_t __fastcall Picture(const std::uint32_t* picture, void* edx, std::uint32_t colour, int x, int y, int width, int height, int a, int b) {
    if (s->wide > 1 && picture && picture[0] && picture[1]) {
        const Size full = Current();
        if (!width) width = full.width;
        if (!height) height = full.height;
        FitAcross(static_cast<int>(picture[0]), static_cast<int>(picture[1]), x, width, height);
    }
    return g_picture(picture, edx, colour, x, y, width, height, a, b);
}

// A miracle's gesture has its place in the bottom right corner, sized by the
// screen's width; the ring drawn in it is sized by the view.
void __cdecl Icon(int which, float* from, float* to) {
    g_icon(which, from, to);
    if (s->wide == 1) return;
    const Size full = Current();
    for (float* corner : {from, to}) {
        corner[0] = TowardsEdge(corner[0], full.width, s->wide);
        corner[1] = TowardsEdge(corner[1], full.height, s->wide);
    }
}

// A cinematic's text runs the screen's whole width, and starts at its left
// edge. It keeps the place it has on a screen of the player's own shape.
std::uintptr_t __fastcall TextRect(char* self, void* edx, int* rect) {
    const bool update = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) == s->d.textRectReturn;
    const std::uintptr_t r = g_textRect(self, edx, rect);
    // Text made since the switch was made at the new height.
    if (!update || self != s->textHolder) s->textGrowth = 1;
    s->textHolder = self;
    if (s->textGrowth != 1) {
        char* text = *reinterpret_cast<char**>(self + found::Display::kText);
        *reinterpret_cast<float*>(text + found::Display::kTextHeight) *= s->textGrowth;
        *reinterpret_cast<float*>(text + found::Display::kTextFullHeight) *= s->textGrowth;
        s->textGrowth = 1;
    }
    if (s->wide > 1) Narrow(rect[0], rect[2], s->wide);
    return r;
}

template <class Fn>
void Hook(std::uintptr_t target, void* detour, Fn& original, const char* what) {
    cameraunlock::hooks::CreateHookOrThrow(target, detour, &original, what);
    cameraunlock::hooks::EnableHookOrThrow(target, what);
    log::Line("screen: hooked %s at %p", what, reinterpret_cast<void*>(target));
}

}  // namespace

void Install(const found::Display& display) {
    s = new State();
    s->d = display;
    Hook(display.setFov, reinterpret_cast<void*>(&SetFov), g_setFov, "the view's width");
    Hook(display.picture, reinterpret_cast<void*>(&Picture), g_picture, "the picture draw");
    Hook(display.gestureRect, reinterpret_cast<void*>(&Icon), g_icon, "the gestures' place");
    Hook(display.textRect, reinterpret_cast<void*>(&TextRect), g_textRect, "the text's place");
    Hook(display.flip, reinterpret_cast<void*>(&Flip), g_flip, "the flip");
}

void WorldDrawn() {
    if (s) s->worldDrawn = true;
}

double Wide() { return s ? s->wide : 1; }

}  // namespace uht::lionhead::screen
