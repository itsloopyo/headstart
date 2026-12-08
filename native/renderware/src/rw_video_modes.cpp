// SPDX-License-Identifier: LicenseRef-Headstart AND Zlib
// Copyright (c) 2026 itsloopyo

#include "rw_video_modes.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "memory.h"
#include "rw_hook.h"
#include "rw_live.h"

namespace uht::rw::video_modes {
namespace {

namespace log = cameraunlock::logging;

// A video mode's leading fields: its size, depth, flags, refresh rate and format
// (layout after plugin-sdk's shared/RenderWare.h, zlib licence).
struct VideoMode {
    std::int32_t width, height, depth, flags;
    std::int32_t refRate, format;
};
constexpr std::int32_t kExclusive = 0x1;  // a fullscreen mode

using NumModesFn = std::int32_t(__cdecl*)();
using ModeInfoFn = VideoMode*(__cdecl*)(VideoMode*, std::int32_t);
using SetModeFn = std::int32_t(__cdecl*)(std::int32_t);

struct Size {
    int width, height;
};

struct State {
    NumModesFn numModes = nullptr;
    ModeInfoFn modeInfo = nullptr;
    std::vector<std::string> width, height;
    std::atomic<std::int32_t> windowed{-1};
    std::vector<Size> sizes;
    std::atomic<HWND> window{nullptr};
    // Set on the watcher thread, read on the dialog's.
    std::atomic<HWND> list{nullptr};
    std::atomic<WNDPROC> dialogProc{nullptr};
    // The list's length once ours were added.
    std::atomic<int> count{-1};
    // The windowed size picked in the list, width in the high half, or -1.
    std::atomic<std::int64_t> picked{-1};
    std::atomic<bool> modeSet{false};
};
State* g = nullptr;
void* g_setMode = nullptr;

// The dialog's thread answers these; one it does not answer within the
// timeout (the dialog closing, or the game busy) gives no answer at all.
bool Send(HWND window, UINT message, WPARAM w, LPARAM l, LRESULT& out) {
    DWORD_PTR result = 0;
    if (!SendMessageTimeoutA(window, message, w, l, SMTO_BLOCK | SMTO_ABORTIFHUNG, 200, &result)) return false;
    out = static_cast<LRESULT>(result);
    return true;
}

bool ItemText(HWND list, int i, std::string& text) {
    LRESULT n = 0;
    if (!Send(list, CB_GETLBTEXTLEN, static_cast<WPARAM>(i), 0, n) || n == CB_ERR) return false;
    text.assign(static_cast<std::size_t>(n) + 1, '\0');
    LRESULT copied = 0;
    if (!Send(list, CB_GETLBTEXT, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(text.data()), copied) || copied == CB_ERR) return false;
    text.resize(static_cast<std::size_t>(copied));
    return true;
}

std::string SizeText(const Size& s) {
    char text[64];
    std::snprintf(text, sizeof(text), "%d x %d windowed", s.width, s.height);
    return text;
}

// The size an entry of ours names ("W x H windowed"), or -1. Entries are
// read by their text, since the game may sort or refill its list.
std::int64_t SizeNamed(const std::string& text) {
    int w = 0, h = 0, end = 0;
    if (std::sscanf(text.c_str(), "%d x %d windowed%n", &w, &h, &end) != 2 || end != static_cast<int>(text.size()) || w <= 0 || h <= 0)
        return -1;
    return (static_cast<std::int64_t>(w) << 32) | static_cast<std::uint32_t>(h);
}

// A combo box whose entries, other than ours, each hold an exclusive mode's
// number and name its width and height.
bool IsModeList(HWND list, std::int32_t modes) {
    LRESULT n = 0;
    if (!Send(list, CB_GETCOUNT, 0, 0, n) || n <= 0) return false;
    int game = 0;
    for (int i = 0; i < static_cast<int>(n); ++i) {
        LRESULT data = 0;
        std::string text;
        if (!Send(list, CB_GETITEMDATA, static_cast<WPARAM>(i), 0, data) || !ItemText(list, i, text)) return false;
        if (data == g->windowed.load() && SizeNamed(text) >= 0) continue;
        if (data < 0 || data >= modes) return false;
        VideoMode m{};
        if (!g->modeInfo(&m, static_cast<std::int32_t>(data)) || !(m.flags & kExclusive)) return false;
        if (text.find(std::to_string(m.width)) == std::string::npos || text.find(std::to_string(m.height)) == std::string::npos) return false;
        ++game;
    }
    return game > 0;
}

RECT FrameFor(HWND window, int width, int height) {
    RECT r{0, 0, width, height};
    AdjustWindowRectEx(&r, static_cast<DWORD>(GetWindowLongW(window, GWL_STYLE)), GetMenu(window) != nullptr,
                       static_cast<DWORD>(GetWindowLongW(window, GWL_EXSTYLE)));
    return r;
}

RECT WorkArea(HWND window) {
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY), &info);
    return info.rcWork;
}

// The list's entries for the windowed sizes it does not hold yet, added from
// this thread; the combo box runs them on the dialog's own.
void Augment(HWND list) {
    for (const Size& s : g->sizes) {
        const std::string text = SizeText(s);
        LRESULT at = 0;
        if (!Send(list, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1), reinterpret_cast<LPARAM>(text.c_str()), at)) return;
        if (at != CB_ERR) continue;
        if (!Send(list, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()), at) || at < 0) return;
        LRESULT set = 0;
        if (!Send(list, CB_SETITEMDATA, static_cast<WPARAM>(at), static_cast<LPARAM>(g->windowed.load()), set)) return;
    }
    LRESULT n = 0;
    if (Send(list, CB_GETCOUNT, 0, 0, n)) g->count.store(static_cast<int>(n));
}

// The windowed size selected in the list, or -1 for one of the game's modes.
void ReadPick(HWND list) {
    LRESULT at = 0;
    std::string text;
    if (!Send(list, CB_GETCURSEL, 0, 0, at) || at == CB_ERR || !ItemText(list, static_cast<int>(at), text)) {
        g->picked.store(-1);
        return;
    }
    g->picked.store(SizeNamed(text));
}

// The dialog's own window procedure, on its thread: the pick is read as the
// player confirms it, before the dialog closes.
LRESULT CALLBACK DialogProc(HWND dialog, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_COMMAND && LOWORD(w) == IDOK) ReadPick(g->list.load());
    return CallWindowProcA(g->dialogProc.load(), dialog, message, w, l);
}

// Where the game keeps the screen's size, as RenderWare's skeleton does for a
// fullscreen mode: its cameras are made at that size. Runs in the game's own
// call, so a value that cannot be written is logged, not thrown.
void SetScreenSize(int width, int height) {
    for (const auto& [names, value] : {std::pair{&g->width, width}, std::pair{&g->height, height}})
        for (const std::string& name : *names) {
            const std::uintptr_t at = live::AddressOf(name);
            if (!at || !cameraunlock::memory::RangeWritable(at, sizeof(std::int32_t))) {
                log::Line("video modes: %s cannot be written, so the game draws at its old size in the corner of the window", name.c_str());
                continue;
            }
            *reinterpret_cast<std::int32_t*>(at) = value;
        }
}

// RwEngineSetVideoMode, on the game's thread once the player has picked a
// mode and before RenderWare makes its device: the windowed mode draws into
// the game's window at its client size, so a windowed size picked in the list
// sizes the window first.
std::int32_t __cdecl SetMode(std::int32_t mode) {
    g->modeSet.store(true);
    const std::int64_t picked = g->picked.exchange(-1);
    HWND window = g->window.load();
    if (mode != g->windowed.load() || picked < 0 || !window) {
        if (mode == g->windowed.load())
            log::Line("video modes: the game starts in RenderWare's windowed mode %d with no windowed size picked in the list%s", mode,
                      window ? "" : " and no window to size");
        return reinterpret_cast<SetModeFn>(g_setMode)(mode);
    }
    const Size s{static_cast<int>(picked >> 32), static_cast<int>(picked & 0xFFFFFFFF)};
    const RECT frame = FrameFor(window, s.width, s.height);
    const RECT work = WorkArea(window);
    const int w = frame.right - frame.left, h = frame.bottom - frame.top;
    const int x = work.left + std::max(0L, ((work.right - work.left) - w) / 2);
    const int y = work.top + std::max(0L, ((work.bottom - work.top) - h) / 2);
    SetWindowPos(window, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    RECT client{};
    GetClientRect(window, &client);
    const std::int32_t result = reinterpret_cast<SetModeFn>(g_setMode)(mode);
    if (!result) {
        log::Line("video modes: RenderWare refused its windowed mode %d", mode);
        return result;
    }
    SetScreenSize(client.right, client.bottom);
    log::Line("video modes: the game starts in RenderWare's windowed mode %d at %dx%d; its window is %dx%d at %d,%d with a %ldx%ld client",
              mode, s.width, s.height, w, h, x, y, client.right, client.bottom);
    return result;
}

struct Found {
    HWND dialog = nullptr, list = nullptr;
};

Found FindList(std::int32_t modes) {
    struct Search {
        std::int32_t modes;
        Found found;
    } search{modes, {}};
    EnumWindows(
        [](HWND window, LPARAM param) -> BOOL {
            auto& s = *reinterpret_cast<Search*>(param);
            DWORD pid = 0;
            GetWindowThreadProcessId(window, &pid);
            char cls[16]{};
            GetClassNameA(window, cls, sizeof(cls));
            if (pid != GetCurrentProcessId() || !IsWindowVisible(window) || std::string(cls) != "#32770") return TRUE;
            s.found.dialog = window;
            EnumChildWindows(
                window,
                [](HWND child, LPARAM param) -> BOOL {
                    auto& s = *reinterpret_cast<Search*>(param);
                    char cls[16]{};
                    GetClassNameA(child, cls, sizeof(cls));
                    if (std::string(cls) != "ComboBox" || !IsModeList(child, s.modes)) return TRUE;
                    s.found.list = child;
                    return FALSE;
                },
                param);
            return s.found.list ? FALSE : TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
    if (!search.found.list) search.found.dialog = nullptr;
    return search.found;
}

// The windowed sizes the list offers: each exclusive mode's, and the 21:9
// sizes, that fit the screen's work area with the game window's frame.
std::vector<Size> SizesFor(HWND window, const std::vector<VideoMode>& modes) {
    std::vector<Size> all{{2560, 1080}, {3440, 1440}};
    for (const VideoMode& m : modes)
        if (m.flags & kExclusive) all.push_back({m.width, m.height});
    const RECT work = WorkArea(window);
    std::vector<Size> out;
    for (const Size& s : all) {
        const RECT frame = FrameFor(window, s.width, s.height);
        if (frame.right - frame.left > work.right - work.left || frame.bottom - frame.top > work.bottom - work.top) continue;
        const bool seen = std::any_of(out.begin(), out.end(), [&s](const Size& o) { return o.width == s.width && o.height == s.height; });
        if (!seen) out.push_back(s);
    }
    std::sort(out.begin(), out.end(), [](const Size& a, const Size& b) {
        return std::pair(a.width * a.height, a.width) < std::pair(b.width * b.height, b.width);
    });
    return out;
}

// RenderWare's modes, read once the game shows its dialog: RenderWare is open by then.
bool ReadModes(std::vector<VideoMode>& modes) {
    const std::int32_t count = g->numModes();
    std::string listed;
    std::int32_t windowed = -1;
    for (std::int32_t i = 0; i < count; ++i) {
        VideoMode m{};
        if (!g->modeInfo(&m, i)) throw std::runtime_error("RenderWare gave no information on its video mode " + std::to_string(i));
        modes.push_back(m);
        char text[64];
        std::snprintf(text, sizeof(text), "%s%d %dx%dx%d%s", listed.empty() ? "" : ", ", i, m.width, m.height, m.depth,
                      (m.flags & kExclusive) ? "" : " windowed");
        listed += text;
        if (m.flags & kExclusive) continue;
        if (windowed >= 0) {
            log::Line("video modes: RenderWare has more than one windowed mode (%d and %d), so no windowed sizes are added", windowed, i);
            return false;
        }
        windowed = i;
    }
    log::Line("video modes: RenderWare has %d modes: %s", count, listed.c_str());
    if (windowed < 0) log::Line("video modes: RenderWare has no windowed mode, so no windowed sizes are added");
    g->windowed.store(windowed);
    return windowed >= 0;
}

bool AnyDialog() {
    bool any = false;
    EnumWindows(
        [](HWND window, LPARAM param) -> BOOL {
            DWORD pid = 0;
            GetWindowThreadProcessId(window, &pid);
            char cls[16]{};
            GetClassNameA(window, cls, sizeof(cls));
            // The mode dialog holds a combo box; a message box holds none.
            if (pid != GetCurrentProcessId() || !IsWindowVisible(window) || std::string(cls) != "#32770") return TRUE;
            if (!FindWindowExA(window, nullptr, "ComboBox", nullptr)) return TRUE;
            *reinterpret_cast<bool*>(param) = true;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&any));
    return any;
}

void Watch() {
    const auto start = std::chrono::steady_clock::now();
    std::vector<VideoMode> modes;
    bool read = false, seen = false;
    auto lastSeen = start;
    for (;;) {
        const auto now = std::chrono::steady_clock::now();
        if (!read && AnyDialog()) {
            read = true;
            if (!ReadModes(modes)) return;
        }
        const Found found = read ? FindList(static_cast<std::int32_t>(modes.size())) : Found{};
        if (found.list) {
            lastSeen = now;
            if (!seen) {
                seen = true;
                HWND window = GetWindow(found.dialog, GW_OWNER);
                if (!window) {
                    log::Line("video modes: the mode list's dialog has no owner window to size, so no windowed sizes are added");
                    return;
                }
                g->window.store(window);
                g->list.store(found.list);
                // The dialog's procedure as GetWindowLongPtrA gives it is stored before ours goes in, since its messages
                // reach DialogProc from then on. For a Unicode dialog each A call hands back its own thunk to the same
                // procedure, so the two values differ and either can be called through CallWindowProcA.
                g->dialogProc.store(reinterpret_cast<WNDPROC>(GetWindowLongPtrA(found.dialog, GWLP_WNDPROC)));
                const auto replaced = reinterpret_cast<WNDPROC>(
                    SetWindowLongPtrA(found.dialog, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&DialogProc)));
                if (!replaced) {
                    log::Line("video modes: the mode list's dialog could not be followed (error %lu), so no windowed sizes are added", GetLastError());
                    return;
                }
                g->dialogProc.store(replaced);
                g->sizes = SizesFor(window, modes);
                std::string sizes;
                for (const Size& s : g->sizes) sizes += (sizes.empty() ? "" : ", ") + std::to_string(s.width) + "x" + std::to_string(s.height);
                log::Line("video modes: the mode list is up; adding %zu windowed sizes: %s", g->sizes.size(), sizes.c_str());
            }
            LRESULT n = 0;
            if (Send(found.list, CB_GETCOUNT, 0, 0, n) && static_cast<int>(n) != g->count.load()) Augment(found.list);
        } else if (seen ? now - lastSeen > std::chrono::seconds(2) : now - start > std::chrono::seconds(30)) {
            if (!seen) log::Line("video modes: no video mode list came up within 30 s of the backend starting, so no windowed sizes are added");
            return;
        }
        // Often enough that the list is filled before the player opens it.
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

}  // namespace

bool ModeSet() { return g && g->modeSet.load(); }

void Start(const profile::VideoModes& modes) {
    g = new State();
    g->numModes = reinterpret_cast<NumModesFn>(live::FunctionAddress(modes.count));
    g->modeInfo = reinterpret_cast<ModeInfoFn>(live::FunctionAddress(modes.info));
    g->width = modes.width;
    g->height = modes.height;
    HookFunction(modes.set, reinterpret_cast<void*>(&SetMode), g_setMode);
    std::thread([] {
        try {
            Watch();
        } catch (const std::exception& e) {
            log::Line("video modes: %s; no windowed sizes are added", e.what());
        }
    }).detach();
}

}  // namespace uht::rw::video_modes
