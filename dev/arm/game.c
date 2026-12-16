// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// A stand-in for a Windows game, as HeadStart sees one on Linux: a program with a window and Vulkan
// loaded. It paints the window without Vulkan, as Proton's DXVK crashes under ARM Wine's emulation.

#include <windows.h>

typedef struct { int type; const void *next; unsigned flags; const void *app; unsigned layers; const void *names; unsigned extensions; const void *extension_names; } InstanceInfo;
typedef int(WINAPI *CreateInstance)(const InstanceInfo *, const void *, void **);

static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    static int step;
    if (message == WM_DESTROY) PostQuitMessage(0);
    if (message == WM_TIMER) InvalidateRect(window, NULL, FALSE);
    if (message == WM_PAINT) {
        PAINTSTRUCT paint;
        RECT all;
        HDC dc = BeginPaint(window, &paint);
        GetClientRect(window, &all);
        step = (step + 2) % 200;
        HBRUSH brush = CreateSolidBrush(RGB(30, 60 + (step < 100 ? step : 200 - step), 130));
        FillRect(dc, &all, brush);
        DeleteObject(brush);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        DrawTextA(dc, GetCommandLineA() && strstr(GetCommandLineA(), "x11") ? "Stand-in game, drawing through X11" : "Stand-in game, drawing through Wayland", -1, &all, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        EndPaint(window, &paint);
        return 0;
    }
    return DefWindowProcA(window, message, w, l);
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR command, int show) {
    (void)previous, (void)command, (void)show;
    HMODULE vulkan = LoadLibraryA("vulkan-1.dll");
    CreateInstance create = vulkan ? (CreateInstance)(void *)GetProcAddress(vulkan, "vkCreateInstance") : NULL;
    InstanceInfo info = {.type = 1};
    void *made = NULL;
    if (!create || create(&info, NULL, &made) != 0) return 2;
    WNDCLASSA cls = {.lpfnWndProc = Proc, .hInstance = instance, .lpszClassName = "StandInGame", .hCursor = LoadCursor(NULL, IDC_ARROW)};
    RegisterClassA(&cls);
    HWND window = CreateWindowA("StandInGame", "Stand-in game", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 640, 400, NULL, NULL, instance, NULL);
    SetTimer(window, 1, 40, NULL);
    MSG message;
    while (GetMessageA(&message, NULL, 0, 0) > 0) DispatchMessageA(&message);
    return 0;
}
