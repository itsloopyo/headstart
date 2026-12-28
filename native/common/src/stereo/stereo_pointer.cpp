// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_pointer.h"

#include <MinHook.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <stdexcept>
#include <string>

namespace uht::stereo {
namespace {

using SetCursorFn = HCURSOR(WINAPI*)(HCURSOR);
SetCursorFn g_setCursor = nullptr;
std::atomic<bool> g_drawnByGame{false};
std::atomic<bool> g_off{false};
// The pointer the game last asked for, whether or not Windows was given it.
std::atomic<HCURSOR> g_asked{nullptr};

HWND OurWindowInFront() {
    const HWND window = GetForegroundWindow();
    DWORD pid = 0;
    if (window) GetWindowThreadProcessId(window, &pid);
    return pid == GetCurrentProcessId() ? window : nullptr;
}

HCURSOR WINAPI SetCursorDetour(HCURSOR cursor) {
    const HCURSOR before = g_asked.exchange(cursor);
    const HCURSOR shown = g_setCursor(g_off.load() && OurWindowInFront() ? nullptr : cursor);
    return shown ? shown : before;
}

[[noreturn]] void Fail(const char* what) {
    throw std::runtime_error(std::string("3D: the mouse pointer: ") + what + " failed with Win32 error " + std::to_string(GetLastError()));
}

struct GdiObject {
    void operator()(HGDIOBJ o) const { DeleteObject(o); }
};
using Bitmap = std::unique_ptr<std::remove_pointer_t<HBITMAP>, GdiObject>;
struct GdiContext {
    void operator()(HDC dc) const { DeleteDC(dc); }
};

}  // namespace

std::optional<PointerImage> ImageOf(HCURSOR cursor) {
    ICONINFO info{};
    if (!GetIconInfo(cursor, &info)) return std::nullopt;
    const Bitmap colour(info.hbmColor), mask(info.hbmMask);
    BITMAP size{};
    if (!GetObjectW(colour ? colour.get() : mask.get(), sizeof(size), &size)) Fail("GetObject");
    PointerImage image;
    image.width = size.bmWidth;
    // A pointer without colours keeps its two masks one over the other in a bitmap twice as tall.
    image.height = colour ? size.bmHeight : size.bmHeight / 2;
    image.hotX = static_cast<int>(info.xHotspot);
    image.hotY = static_cast<int>(info.yHotspot);

    const std::unique_ptr<std::remove_pointer_t<HDC>, GdiContext> dc(CreateCompatibleDC(nullptr));
    if (!dc) Fail("CreateCompatibleDC");
    BITMAPINFO format{};
    format.bmiHeader.biSize = sizeof(format.bmiHeader);
    format.bmiHeader.biWidth = image.width;
    format.bmiHeader.biHeight = -image.height;
    format.bmiHeader.biPlanes = 1;
    format.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    const Bitmap canvas(CreateDIBSection(dc.get(), &format, DIB_RGB_COLORS, &bits, nullptr, 0));
    if (!canvas) Fail("CreateDIBSection");
    const std::size_t count = static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height);
    auto* pixels = static_cast<std::uint32_t*>(bits);
    const HGDIOBJ before = SelectObject(dc.get(), canvas.get());
    // Drawn over black and over white: what differs is how much shows through, whichever of the
    // kinds of pointer it is.
    bool drawn = true;
    const auto over = [&](std::uint32_t ground) {
        std::fill_n(pixels, count, ground);
        drawn &= DrawIconEx(dc.get(), 0, 0, cursor, image.width, image.height, 0, nullptr, DI_NORMAL) != FALSE;
        GdiFlush();
        return std::vector<std::uint32_t>(pixels, pixels + count);
    };
    const std::vector<std::uint32_t> black = over(0), white = over(0x00FFFFFF);
    SelectObject(dc.get(), before);
    if (!drawn) return std::nullopt;
    image.bgra.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        const int through = static_cast<int>(white[i] >> 8 & 0xFF) - static_cast<int>(black[i] >> 8 & 0xFF);
        // A pointer that inverts what is under it is lighter over black than over white: shown solid.
        const std::uint32_t alpha = static_cast<std::uint32_t>(255 - std::clamp(through, 0, 255));
        image.bgra[i] = alpha << 24 | (black[i] & 0x00FFFFFF);
    }
    return image;
}

void GameDrawsPointer() { g_drawnByGame.store(true); }

std::optional<PointerNow> PointerOver() {
    if (g_drawnByGame.load()) return std::nullopt;
    const HWND window = OurWindowInFront();
    CURSORINFO info{sizeof(info), 0, nullptr, {}};
    if (!window || !GetCursorInfo(&info) || !(info.flags & CURSOR_SHOWING)) return std::nullopt;
    PointerNow now;
    now.cursor = info.hCursor ? info.hCursor : g_off.load() ? g_asked.load() : nullptr;
    RECT inside{};
    POINT at = info.ptScreenPos;
    if (!now.cursor || !GetClientRect(window, &inside) || !ScreenToClient(window, &at) || !PtInRect(&inside, at)) return std::nullopt;
    now.width = inside.right;
    now.height = inside.bottom;
    now.x = static_cast<float>(at.x) / static_cast<float>(now.width);
    now.y = static_cast<float>(at.y) / static_cast<float>(now.height);
    return now;
}

void KeepPointerOff(bool off) {
    if (off == g_off.load()) return;
    if (off && !g_setCursor) {
        void* target = nullptr;
        const MH_STATUS made =
            MH_CreateHookApiEx(L"user32.dll", "SetCursor", reinterpret_cast<void*>(&SetCursorDetour), reinterpret_cast<void**>(&g_setCursor), &target);
#ifdef UHT_DEV_INPUT
        // A test's scripted input, in this same DLL, has the one hook MinHook takes on a function: the pointer Windows draws stays on.
        if (made == MH_ERROR_ALREADY_CREATED) g_setCursor = &SetCursor;
        else
#endif
        if (made != MH_OK || MH_EnableHook(target) != MH_OK)
            throw std::runtime_error("3D: SetCursor could not be hooked, so the mouse pointer cannot be drawn for each eye");
        CURSORINFO info{sizeof(info), 0, nullptr, {}};
        if (GetCursorInfo(&info)) g_asked.store(info.hCursor);
    }
    g_off.store(off);
    // The game sets its pointer when Windows asks it to, which is as the mouse moves: asked now, a
    // mouse that lies still is right as well.
    if (const HWND window = OurWindowInFront()) PostMessageW(window, WM_SETCURSOR, reinterpret_cast<WPARAM>(window), MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
}

void KeepPointerIn(bool in) {
    static std::optional<RECT> held;
    RECT inside{}, now{};
    if (!in) {
        // A hold the game has put on since is the game's.
        if (held && GetClipCursor(&now) && EqualRect(&now, &*held)) ClipCursor(nullptr);
        held.reset();
        return;
    }
    const HWND window = OurWindowInFront();
    // Windows lifts the hold itself as another program comes to the front.
    if (!window || !GetClientRect(window, &inside) || !GetClipCursor(&now)) return;
    MapWindowPoints(window, nullptr, reinterpret_cast<POINT*>(&inside), 2);
    if (now.left >= inside.left && now.top >= inside.top && now.right <= inside.right && now.bottom <= inside.bottom) return;
    // Windows takes off what lies outside the desktop, and it is what is left that is compared later.
    if (ClipCursor(&inside) && GetClipCursor(&now)) held = now;
}

void PointerLayer::Place(float (&box)[4], const std::optional<PointerNow>& now, const std::function<void(const PointerImage&)>& set) {
    if (!now) return;
    if (now->cursor != shown_) {
        std::optional<PointerImage> image = ImageOf(now->cursor);
        if (!image) return;
        image_ = std::move(*image);
        set(image_);
        shown_ = now->cursor;
    }
    const float w = static_cast<float>(now->width), h = static_cast<float>(now->height);
    box[0] = now->x - static_cast<float>(image_.hotX) / w;
    box[1] = now->y - static_cast<float>(image_.hotY) / h;
    box[2] = static_cast<float>(image_.width) / w;
    box[3] = static_cast<float>(image_.height) / h;
}

}  // namespace uht::stereo
