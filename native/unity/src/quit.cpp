// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "quit.h"

#include <Windows.h>

#include <cwchar>

namespace uht::unity {

namespace {

constexpr wchar_t kGamesProc[] = L"HeadStart.GamesProc";

LRESULT CALLBACK Quitting(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_DPICHANGED) return DefWindowProcW(window, message, w, l);
    const auto games = reinterpret_cast<WNDPROC>(GetPropW(window, kGamesProc));
    return CallWindowProcW(games, window, message, w, l);
}

BOOL CALLBACK Take(HWND window, LPARAM) {
    wchar_t name[32];
    if (!GetClassNameW(window, name, 32) || std::wcscmp(name, L"UnityWndClass") != 0 || GetPropW(window, kGamesProc)) return TRUE;
    const LONG_PTR games = GetWindowLongPtrW(window, GWLP_WNDPROC);
    if (games && SetPropW(window, kGamesProc, reinterpret_cast<HANDLE>(games)))
        SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&Quitting));
    return TRUE;
}

BOOL CALLBACK Give(HWND window, LPARAM) {
    const auto games = reinterpret_cast<LONG_PTR>(GetPropW(window, kGamesProc));
    // One that another program has put its own procedure on since still calls ours, which then stays.
    if (!games || GetWindowLongPtrW(window, GWLP_WNDPROC) != reinterpret_cast<LONG_PTR>(&Quitting)) return TRUE;
    SetWindowLongPtrW(window, GWLP_WNDPROC, games);
    RemovePropW(window, kGamesProc);
    return TRUE;
}

}  // namespace

void LeaveDpiToWindows() { EnumThreadWindows(GetCurrentThreadId(), &Take, 0); }

void GiveDpiBack() { EnumThreadWindows(GetCurrentThreadId(), &Give, 0); }

}  // namespace uht::unity
