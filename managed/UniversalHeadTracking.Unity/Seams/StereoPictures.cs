// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Reflection;
using System.Runtime.CompilerServices;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>Hands a frame's three pictures to native/common's stereo presenter, each off the screen the game has just drawn it to.</summary>
    internal abstract class StereoPictures
    {
        // PresenterD3D11::Step.
        public const int Left = 0, Hud = 1, Right = 2;

        protected readonly Action<IntPtr, int> Issue;

        protected StereoPictures(Action<IntPtr, int> issue)
        {
            Issue = issue;
        }

        /// <summary>
        /// The screen's picture is `step` of the frame planned as `slot`, of which Right is the last. The screen is
        /// cleared for the next one.
        /// </summary>
        public void Take(int slot, int step)
        {
            RenderTextures.BindScreen();
            TakeScreen(slot, step);
        }

        /// <summary>3D is on, and the frame has no pictures.</summary>
        public virtual void Flat() { }

        /// <summary>A frame with 3D off.</summary>
        public virtual void Rest() { }

        public virtual void Dispose() { }

        protected abstract void TakeScreen(int slot, int step);

        /// <summary>For the renderer the game draws with, or null with why not.</summary>
        public static StereoPictures For(string renderer, Action<IntPtr, int> issue, out string why)
        {
            why = null;
            if (renderer == "Direct3D9") return new StereoPicturesD3D9(issue);
            if (renderer == "Direct3D11") return new StereoPicturesD3D11(issue);
            if (renderer == "Direct3D12") return StereoPicturesD3D12.Create(issue, out why);
            why = "the game draws with " + renderer + ", and 3D needs Direct3D 9, 11 or 12";
            return null;
        }
    }

    /// <summary>The presenter copies what the game has bound and clears it.</summary>
    internal sealed class StereoPicturesD3D11 : StereoPictures
    {
        private readonly IntPtr _events = Events();

        public StereoPicturesD3D11(Action<IntPtr, int> issue) : base(issue) { }

        protected override void TakeScreen(int slot, int step) => Issue(_events, slot * 3 + step);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern IntPtr Events();
    }

    /// <summary>The same on Direct3D 9.</summary>
    internal sealed class StereoPicturesD3D9 : StereoPictures
    {
        private readonly IntPtr _events = Events();

        public StereoPicturesD3D9(Action<IntPtr, int> issue) : base(issue) { }

        protected override void TakeScreen(int slot, int step) => Issue(_events, slot * 3 + step);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern IntPtr Events();
    }

    /// <summary>
    /// Only the engine knows what state its back buffer is in on Direct3D 12, so it makes the copies
    /// itself, into textures of ours that need no state. The presenter packs those as the frame is shown.
    /// </summary>
    internal sealed class StereoPicturesD3D12 : StereoPictures
    {
        // dllmain.cpp's StereoEvent12: Plan::kSlots to a pair of textures, and one more for a flat frame.
        private const int SlotsAPair = 4, FlatFrame = 8;

        private delegate void CaptureInto(RenderTexture to);

        private readonly IntPtr _events = Events();
        private readonly CaptureInto _capture;

        private int _width, _height, _pair;
        private RenderTexture _screen;
        private Texture2D _eyes, _hud;

        private StereoPicturesD3D12(Action<IntPtr, int> issue, CaptureInto capture) : base(issue)
        {
            _capture = capture;
        }

        public static StereoPicturesD3D12 Create(Action<IntPtr, int> issue, out string why)
        {
            // A module of its own since Unity 2017.2.
            Type capturer = Type.GetType("UnityEngine.ScreenCapture, UnityEngine.ScreenCaptureModule");
            var capture = RenderTextures.Bind<CaptureInto>(capturer, "CaptureScreenshotIntoRenderTexture");
            why = capture == null || !Textures12.Exist || !RenderTextures.ClearsScreen ? "this Unity cannot copy its own screen on Direct3D 12" : null;
            return why == null ? new StereoPicturesD3D12(issue, capture) : null;
        }

        protected override void TakeScreen(int slot, int step)
        {
            if (step != Right) Match(Screen.width, Screen.height);
            _capture(_screen);
            Textures12.Copy(_screen, _width, _height, step == Hud ? _hud : _eyes, step == Right ? _width : 0);
            if (step == Right)
            {
                Issue(_events, _pair * SlotsAPair + slot);
                return;
            }
            RenderTextures.ClearBoundScreen(step == Left ? new Color(0f, 0f, 0f, 0f) : new Color(0f, 0f, 0f, 1f));
        }

        public override void Flat() => Issue(_events, FlatFrame);

        public override void Rest() => Dispose();

        public override void Dispose()
        {
            if (_screen == null) return;
            UnityEngine.Object.Destroy(_screen);
            UnityEngine.Object.Destroy(_eyes);
            UnityEngine.Object.Destroy(_hud);
            _screen = null;
            _width = _height = 0;
            Free(_pair);
        }

        private void Match(int width, int height)
        {
            if (_width == width && _height == height) return;
            Dispose();
            _width = width;
            _height = height;
            // The other pair: the render thread is still on its way through frames with the one before.
            _pair ^= 1;
            _screen = RenderTextures.Make(width, height, 0, 1, out IntPtr native);
            _eyes = Textures12.Wrap(Make(_pair, 0, native), width * 2, height);
            _hud = Textures12.Wrap(Make(_pair, 1, native), width, height);
        }

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern IntPtr Events();

        // A texture on the device `like` is on: 0 for the two eyes side by side, each `like`'s size, 1 for the HUD.
        // Zero, with the reason in the log, when Direct3D refuses it.
        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern IntPtr Make(int pair, int which, IntPtr like);

        // Once no frame on its way was drawn into it.
        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void Free(int pair);
    }
}
