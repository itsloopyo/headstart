// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using CameraUnlock.Core.Input;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// The hotkeys, read from the keyboard with GetAsyncKeyState rather than Unity's Input:
    /// a game built on the Input System alone throws from the legacy Input API, and this reads
    /// the same in every Unity version. Keys only count while the game's window has focus.
    /// The binding rules are core's: a binding with modifiers fires while each is held; one
    /// without does not fire while Ctrl and Shift are both held.
    /// </summary>
    public sealed class Hotkeys
    {
        private readonly Binding _toggle, _cycle, _yaw, _aimMode, _firstPerson;
        private readonly uint _pid = (uint)System.Diagnostics.Process.GetCurrentProcess().Id;

        /// <param name="aimMode">TrueFreeLookKey, or null in a game whose profile does not tell when the player aims.</param>
        /// <param name="firstPerson">FirstPersonKey, or null in a game whose profile has no [first_person].</param>
        public Hotkeys(string toggle, string cycleTrackingMode, string yawMode, string aimMode, string firstPerson)
        {
            _toggle = new Binding("ToggleKey", toggle);
            _cycle = new Binding("CycleTrackingModeKey", cycleTrackingMode);
            _yaw = new Binding("YawModeKey", yawMode);
            if (aimMode != null) _aimMode = new Binding("TrueFreeLookKey", aimMode);
            if (firstPerson != null) _firstPerson = new Binding("FirstPersonKey", firstPerson);
            Summary = "toggle [" + toggle + "], cycle tracking mode [" + cycleTrackingMode + "], yaw mode [" + yawMode + "]" +
                      (aimMode != null ? ", aim mode [" + aimMode + "]" : "") +
                      (firstPerson != null ? ", first person [" + firstPerson + "]" : "");
        }

        public string Summary { get; }

        public bool Toggle { get; private set; }
        public bool CycleTrackingMode { get; private set; }
        public bool YawMode { get; private set; }
        public bool AimMode { get; private set; }
        public bool FirstPerson { get; private set; }

        public void Poll()
        {
            bool focused = Focused();
            var held = new Modifiers { Ctrl = Down(VkControl), Shift = Down(VkShift), Alt = Down(VkAlt) };
            Toggle = _toggle.Pressed(focused, held);
            CycleTrackingMode = _cycle.Pressed(focused, held);
            YawMode = _yaw.Pressed(focused, held);
            AimMode = _aimMode != null && _aimMode.Pressed(focused, held);
            FirstPerson = _firstPerson != null && _firstPerson.Pressed(focused, held);
        }

        /// <summary>Every bound key down now counts as already pressed, so it fires only when pressed again.</summary>
        public void SkipHeld()
        {
            _toggle.SkipHeld();
            _cycle.SkipHeld();
            _yaw.SkipHeld();
            _aimMode?.SkipHeld();
            _firstPerson?.SkipHeld();
        }

        private bool Focused()
        {
            IntPtr window = GetForegroundWindow();
            if (window == IntPtr.Zero) return false;
            GetWindowThreadProcessId(window, out uint pid);
            return pid == _pid;
        }

        private struct Modifiers
        {
            public bool Ctrl, Shift, Alt;
        }

        private sealed class Binding
        {
            private readonly List<KeyValuePair<KeyBinding, int>> _keys = new List<KeyValuePair<KeyBinding, int>>();
            private readonly HashSet<int> _held = new HashSet<int>();

            public Binding(string row, string text)
            {
                if (!KeyBindings.TryParse(text, out KeyBinding[] bindings, out string error))
                    throw new InvalidOperationException("[Hotkeys] " + row + "=" + text + ": " + error);
                foreach (KeyBinding b in bindings)
                {
                    int vk = VirtualKey(b.UnityKeyCode);
                    if (vk == 0) throw new InvalidOperationException("[Hotkeys] " + row + "=" + text + ": key code " + b.UnityKeyCode + " has no Windows key");
                    _keys.Add(new KeyValuePair<KeyBinding, int>(b, vk));
                }
            }

            public void SkipHeld()
            {
                for (int i = 0; i < _keys.Count; i++)
                    if (Down(_keys[i].Value)) _held.Add(i);
            }

            // True on the poll a bound key goes down.
            public bool Pressed(bool focused, Modifiers held)
            {
                bool fired = false;
                for (int i = 0; i < _keys.Count; i++)
                {
                    int vk = _keys[i].Value;
                    bool down = focused && Down(vk);
                    if (!down)
                    {
                        _held.Remove(i);
                        continue;
                    }
                    if (!_held.Add(i)) continue;
                    fired |= Allowed(_keys[i].Key.Modifiers, held.Ctrl, held.Shift, held.Alt);
                }
                return fired;
            }

            private static bool Allowed(KeyModifiers m, bool ctrl, bool shift, bool alt)
            {
                if (m == KeyModifiers.None) return !(ctrl && shift);
                return ((m & KeyModifiers.Ctrl) == 0 || ctrl) && ((m & KeyModifiers.Shift) == 0 || shift) && ((m & KeyModifiers.Alt) == 0 || alt);
            }
        }

        private const int VkShift = 0x10, VkControl = 0x11, VkAlt = 0x12;
        // The bit of GetAsyncKeyState's answer that says the key is down now.
        private const int DownNow = 0x8000;

        private static bool Down(int vk) => (GetAsyncKeyState(vk) & DownNow) != 0;

        /// <summary>Unity's KeyCode (as core's key names carry it) to a Windows virtual-key code; 0 for none.</summary>
        public static int VirtualKey(int unityKeyCode)
        {
            int k = unityKeyCode;
            if (k >= 97 && k <= 122) return 'A' + (k - 97);           // A..Z
            if (k >= 48 && k <= 57) return k;                          // Alpha0..9
            if (k >= 256 && k <= 265) return 0x60 + (k - 256);         // Keypad0..9
            if (k >= 282 && k <= 296) return 0x70 + (k - 282);         // F1..F15
            if (k >= 670 && k <= 678) return 0x7F + (k - 670);         // F16..F24
            switch (k)
            {
                case 8: return 0x08;     // Backspace
                case 9: return 0x09;     // Tab
                case 13: return 0x0D;    // Return
                case 19: return 0x13;    // Pause
                case 27: return 0x1B;    // Escape
                case 32: return 0x20;    // Space
                case 127: return 0x2E;   // Delete
                case 266: return 0x6E;   // KeypadPeriod
                case 267: return 0x6F;   // KeypadDivide
                case 268: return 0x6A;   // KeypadMultiply
                case 269: return 0x6D;   // KeypadMinus
                case 270: return 0x6B;   // KeypadPlus
                case 271: return 0x0D;   // KeypadEnter
                case 273: return 0x26;   // UpArrow
                case 274: return 0x28;   // DownArrow
                case 275: return 0x27;   // RightArrow
                case 276: return 0x25;   // LeftArrow
                case 277: return 0x2D;   // Insert
                case 278: return 0x24;   // Home
                case 279: return 0x23;   // End
                case 280: return 0x21;   // PageUp
                case 281: return 0x22;   // PageDown
                case 300: return 0x90;   // Numlock
                case 301: return 0x14;   // CapsLock
                case 302: return 0x91;   // ScrollLock
                case 311: return 0x5B;   // LeftWindows
                case 312: return 0x5C;   // RightWindows
                case 316: return 0x2C;   // Print
                case 319: return 0x5D;   // Menu
                case 44: return 0xBC;    // Comma
                case 45: return 0xBD;    // Minus
                case 46: return 0xBE;    // Period
                case 47: return 0xBF;    // Slash
                case 59: return 0xBA;    // Semicolon
                case 61: return 0xBB;    // Equals
                case 91: return 0xDB;    // LeftBracket
                case 92: return 0xDC;    // Backslash
                case 93: return 0xDD;    // RightBracket
                case 96: return 0xC0;    // BackQuote
                case 39: return 0xDE;    // Quote
                default: return 0;
            }
        }

        // Not [DllImport("user32.dll")]: Unity's Mono looks in <game>_Data\Plugins first, and Outer Wilds
        // ships a Windows Server 2019 user32.dll there that cannot load beside the system one, so every
        // call threw DllNotFoundException. The functions are taken from the user32 already in the process.
        private delegate short GetAsyncKeyStateFn(int vKey);
        private delegate IntPtr GetForegroundWindowFn();
        private delegate uint GetWindowThreadProcessIdFn(IntPtr hWnd, out uint processId);

        private static readonly IntPtr User32 = LoadedModule("user32.dll");
        private static readonly GetAsyncKeyStateFn GetAsyncKeyState = User32Function<GetAsyncKeyStateFn>("GetAsyncKeyState");
        private static readonly GetForegroundWindowFn GetForegroundWindow = User32Function<GetForegroundWindowFn>("GetForegroundWindow");
        private static readonly GetWindowThreadProcessIdFn GetWindowThreadProcessId = User32Function<GetWindowThreadProcessIdFn>("GetWindowThreadProcessId");

        private static IntPtr LoadedModule(string name)
        {
            IntPtr module = GetModuleHandleW(name);
            if (module == IntPtr.Zero) throw new InvalidOperationException(name + " is not loaded in the game (GetModuleHandle error " + Marshal.GetLastWin32Error() + ")");
            return module;
        }

        private static T User32Function<T>(string name) where T : class
        {
            IntPtr f = GetProcAddress(User32, name);
            if (f == IntPtr.Zero) throw new InvalidOperationException("user32.dll exports no " + name + " (GetProcAddress error " + Marshal.GetLastWin32Error() + ")");
            return (T)(object)Marshal.GetDelegateForFunctionPointer(f, typeof(T));
        }

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] private static extern IntPtr GetModuleHandleW(string name);
        [DllImport("kernel32.dll", CharSet = CharSet.Ansi, SetLastError = true, BestFitMapping = false)] private static extern IntPtr GetProcAddress(IntPtr module, string name);
    }
}
