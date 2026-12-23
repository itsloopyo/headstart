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

        private static readonly PropertyInfo ActiveTarget = typeof(RenderTexture).GetProperty("active", BindingFlags.Public | BindingFlags.Static);

        protected readonly Action<IntPtr, int> Issue;

        protected StereoPictures(Action<IntPtr, int> issue)
        {
            Issue = issue;
        }

        /// <summary>The screen's picture is `step` of the frame planned as `slot`. The screen is cleared for the next one.</summary>
        public void Take(int slot, int step)
        {
            // Unity binds the screen when it is asked for it.
            ActiveTarget.SetValue(null, null, null);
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
            if (renderer == "Direct3D11") return new StereoPicturesD3D11(issue);
            if (renderer == "Direct3D12") return StereoPicturesD3D12.Create(issue, out why);
            why = "the game draws with " + renderer + ", and 3D needs Direct3D 11 or 12";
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

    /// <summary>
    /// Only the engine knows what state its back buffer is in on Direct3D 12, so it makes the copies
    /// itself, into textures of ours that need no state. The presenter packs those as the frame is shown.
    /// </summary>
    internal sealed class StereoPicturesD3D12 : StereoPictures
    {
        // dllmain.cpp's StereoEvent12: Plan::kSlots to a pair of textures, and one more for a flat frame.
        private const int SlotsAPair = 4, FlatFrame = 8;
        // More than the render thread and the GPU are ever behind, so nothing draws with what is let go of after them.
        private const int FramesOnTheWay = 60;

        private delegate void CaptureInto(RenderTexture to);
        private delegate void CopyRegion(RenderTexture from, int fromElement, int fromMip, int x, int y, int width, int height, Texture2D to, int toElement, int toMip, int toX, int toY);
        private delegate Texture2D Wrap(int width, int height, TextureFormat format, bool mips, bool linear, IntPtr native);
        private delegate void ClearBound(bool depth, bool color, Color to);
        private delegate void SetViewport(Rect to);

        private readonly IntPtr _events = Events();
        private readonly CaptureInto _capture;
        private readonly CopyRegion _copy;
        private readonly Wrap _wrap;
        private readonly ClearBound _clear;
        private readonly SetViewport _viewport;

        private int _width, _height, _pair;
        // Frames until the pair not in use, and with 3D off all of it, is let go of.
        private int _otherFor, _allFor;
        private RenderTexture _screen;
        private Texture2D _eyes, _hud;

        private StereoPicturesD3D12(Action<IntPtr, int> issue, CaptureInto capture, CopyRegion copy, Wrap wrap, ClearBound clear, SetViewport viewport) : base(issue)
        {
            _capture = capture;
            _copy = copy;
            _wrap = wrap;
            _clear = clear;
            _viewport = viewport;
        }

        public static StereoPicturesD3D12 Create(Action<IntPtr, int> issue, out string why)
        {
            // A module of its own since Unity 2017.2.
            Type capturer = Type.GetType("UnityEngine.ScreenCapture, UnityEngine.ScreenCaptureModule");
            var capture = Bind<CaptureInto>(capturer, "CaptureScreenshotIntoRenderTexture");
            var copy = Bind<CopyRegion>(typeof(Texture2D).Assembly.GetType("UnityEngine.Graphics"), "CopyTexture");
            var wrap = Bind<Wrap>(typeof(Texture2D), "CreateExternalTexture");
            var clear = Bind<ClearBound>(typeof(GL), "Clear");
            var viewport = Bind<SetViewport>(typeof(GL), "Viewport");
            why = capture == null || copy == null || wrap == null || clear == null || viewport == null ? "this Unity cannot copy its own screen on Direct3D 12" : null;
            return why == null ? new StereoPicturesD3D12(issue, capture, copy, wrap, clear, viewport) : null;
        }

        private static T Bind<T>(Type on, string method) where T : class
        {
            if (on == null) return null;
            foreach (MethodInfo m in on.GetMethods(BindingFlags.Public | BindingFlags.Static))
            {
                if (m.Name != method) continue;
                Delegate d = Delegate.CreateDelegate(typeof(T), m, false);
                if (d != null) return d as T;
            }
            return null;
        }

        protected override void TakeScreen(int slot, int step)
        {
            if (step == Left)
            {
                Match(Screen.width, Screen.height);
                _allFor = FramesOnTheWay;
                if (_otherFor > 0 && --_otherFor == 0) Free(_pair ^ 1);
            }
            _capture(_screen);
            _copy(_screen, 0, 0, 0, 0, _width, _height, step == Hud ? _hud : _eyes, 0, 0, step == Right ? _width : 0, 0);
            if (step == Right)
            {
                Issue(_events, _pair * SlotsAPair + slot);
                return;
            }
            // It clears no more than the viewport, and the split camera's is a corner.
            _viewport(new Rect(0f, 0f, _width, _height));
            _clear(true, true, step == Left ? new Color(0f, 0f, 0f, 0f) : new Color(0f, 0f, 0f, 1f));
        }

        public override void Flat() => Issue(_events, FlatFrame);

        public override void Rest()
        {
            if (_allFor == 0 || --_allFor > 0) return;
            Dispose();
            _screen = null;
            _width = _height = _otherFor = 0;
            Free(0);
            Free(1);
        }

        public override void Dispose()
        {
            if (_screen == null) return;
            UnityEngine.Object.Destroy(_screen);
            UnityEngine.Object.Destroy(_eyes);
            UnityEngine.Object.Destroy(_hud);
        }

        private void Match(int width, int height)
        {
            if (_width == width && _height == height) return;
            Dispose();
            _width = width;
            _height = height;
            // The other pair: the render thread is still on its way through frames with the one before.
            _pair ^= 1;
            _otherFor = FramesOnTheWay;
            _screen = (RenderTexture)Activator.CreateInstance(typeof(RenderTexture), width, height, 0);
            _screen.hideFlags = HideFlags.HideAndDontSave;
            // It has no Direct3D texture until it is created.
            typeof(RenderTexture).GetMethod("Create", Type.EmptyTypes).Invoke(_screen, null);
            var native = (IntPtr)typeof(RenderTexture).GetMethod("GetNativeTexturePtr", Type.EmptyTypes).Invoke(_screen, null);
            if (native == IntPtr.Zero) throw new InvalidOperationException("Unity made no texture of " + width + " x " + height);
            _eyes = Ours(Make(_pair, 0, native), width * 2, height);
            _hud = Ours(Make(_pair, 1, native), width, height);
        }

        private Texture2D Ours(IntPtr native, int width, int height)
        {
            if (native == IntPtr.Zero) throw new InvalidOperationException("Direct3D 12 refused a texture of " + width + " x " + height);
            Texture2D t = _wrap(width, height, TextureFormat.RGBA32, false, false, native);
            t.hideFlags = HideFlags.HideAndDontSave;
            return t;
        }

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern IntPtr Events();

        // A texture on the device `like` is on: 0 for the two eyes side by side, each `like`'s size, 1 for the HUD.
        // Zero, with the reason in the log, when Direct3D refuses it.
        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern IntPtr Make(int pair, int which, IntPtr like);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void Free(int pair);
    }
}
