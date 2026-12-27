// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The Forest crashed on exit from full screen: Unity 5.6's window procedure writes the new DPI through an object
// the engine has already freed (TheForest.exe+0x6a12d, 2026-12-27).

#include <Windows.h>

#include <algorithm>
#include <vector>

#include "check.h"
#include "quit.h"

namespace {

std::vector<UINT> g_got;

LRESULT CALLBACK Games(HWND window, UINT message, WPARAM w, LPARAM l) {
    g_got.push_back(message);
    return message == WM_APP ? 42 : DefWindowProcW(window, message, w, l);
}

HWND Window(const wchar_t* name) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = &Games;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = name;
    RegisterClassW(&wc);
    return CreateWindowW(name, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
}

bool Hears(HWND window, UINT message) {
    g_got.clear();
    RECT to{0, 0, 64, 64};
    SendMessageW(window, message, MAKEWPARAM(96, 96), message == WM_DPICHANGED ? reinterpret_cast<LPARAM>(&to) : 0);
    return std::find(g_got.begin(), g_got.end(), message) != g_got.end();
}

}  // namespace

int main() {
    const HWND unity = Window(L"UnityWndClass"), other = Window(L"SomeOtherWindow");
    CHECK(unity && other);
    CHECK(Hears(unity, WM_DPICHANGED));

    uht::unity::LeaveDpiToWindows();
    CHECK(!Hears(unity, WM_DPICHANGED));
    CHECK(SendMessageW(unity, WM_APP, 0, 0) == 42);
    CHECK(Hears(other, WM_DPICHANGED));

    // A quit the game calls off, and then another, asked for twice.
    uht::unity::GiveDpiBack();
    CHECK(Hears(unity, WM_DPICHANGED));
    CHECK(GetWindowLongPtrW(unity, GWLP_WNDPROC) == GetWindowLongPtrW(other, GWLP_WNDPROC));
    uht::unity::GiveDpiBack();
    uht::unity::LeaveDpiToWindows();
    uht::unity::LeaveDpiToWindows();
    CHECK(!Hears(unity, WM_DPICHANGED));
    CHECK(SendMessageW(unity, WM_APP, 0, 0) == 42);
    CHECK(DestroyWindow(unity) && DestroyWindow(other));
    return uht::test::Tally();
}
