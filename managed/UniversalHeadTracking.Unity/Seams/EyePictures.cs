// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Reflection;
using System.Runtime.CompilerServices;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// What the scene is drawn into for each eye, and the textures the native side gets of it: on Direct3D 9 and 11
    /// those themselves, on Direct3D 12 one with the two side by side.
    /// </summary>
    internal sealed class EyePictures
    {
        private const int DepthBits = 24;

        // Not in the stubs the host builds against.
        private static readonly Func<RenderTexture, bool> IsCreated =
            (Func<RenderTexture, bool>)Delegate.CreateDelegate(typeof(Func<RenderTexture, bool>), typeof(RenderTexture).GetMethod("IsCreated"));
        private static readonly MethodInfo Resolve = typeof(RenderTexture).GetMethod("ResolveAntiAliasedSurface", new[] { typeof(RenderTexture) });

        private readonly bool _direct3D12;
        // On Direct3D 12 the one for both, as each eye is copied before the other is drawn.
        private readonly RenderTexture[] _drawn = new RenderTexture[2];
        private readonly IntPtr[] _natives = new IntPtr[2];
        private RenderTexture _resolved;
        private Texture2D _pair;
        private int _width, _height;

        private EyePictures(bool direct3D12)
        {
            _direct3D12 = direct3D12;
        }

        /// <summary>For the renderer the game draws with, or null with why not.</summary>
        public static EyePictures For(string renderer, out string why)
        {
            bool direct3D12 = renderer == "Direct3D12";
            why = !direct3D12 && renderer != "Direct3D11" && renderer != "Direct3D9" ? "it draws with " + renderer + ", and a headset gets its pictures from Direct3D 9, 11 or 12"
                : direct3D12 && !Textures12.Exist ? "this Unity cannot copy a texture of its own on Direct3D 12"
                : null;
            return why == null ? new EyePictures(direct3D12) : null;
        }

        /// <summary>What GetNativeTexturePtr answers for the left eye's, or for both in one.</summary>
        public IntPtr Left => _natives[0];

        /// <summary>For the right eye's; zero where both are in one.</summary>
        public IntPtr Right => _natives[1];

        /// <summary>There, and of this size.</summary>
        public bool Fit(int width, int height)
        {
            if (_width != width || _height != height) return false;
            // Unity loses what it drew into with the device.
            foreach (RenderTexture t in _drawn)
            {
                if (t != null && !IsCreated(t)) return false;
            }
            return true;
        }

        public void Make(int width, int height, int samples)
        {
            Drop();
            if (_direct3D12)
            {
                if (Resolve == null && samples > 1)
                {
                    Log.Line("vr: this Unity cannot turn an anti-aliased texture into a plain one, so the eyes are drawn without the game's " + samples + "x MSAA");
                    samples = 1;
                }
                _drawn[0] = _drawn[1] = RenderTextures.Make(width, height, DepthBits, samples, out IntPtr native);
                if (samples > 1) _resolved = RenderTextures.Make(width, height, 0, 1, out native);
                _natives[0] = MakeEyes12(native, width, height);
                _pair = Textures12.Wrap(_natives[0], width * 2, height);
            }
            else
            {
                for (int i = 0; i < 2; i++) _drawn[i] = RenderTextures.Make(width, height, DepthBits, samples, out _natives[i]);
            }
            _width = width;
            _height = height;
        }

        /// <summary>What an eye's cameras draw into.</summary>
        public RenderTexture Target(int eye) => _drawn[eye];

        /// <summary>That eye is drawn.</summary>
        public void Drew(int eye)
        {
            if (!_direct3D12) return;
            RenderTexture from = _drawn[eye];
            if (_resolved != null)
            {
                Resolve.Invoke(from, new object[] { _resolved });
                from = _resolved;
            }
            Textures12.Copy(from, _width, _height, _pair, eye * _width);
        }

        public void Drop()
        {
            foreach (UnityEngine.Object o in new UnityEngine.Object[] { _drawn[0], _direct3D12 ? null : _drawn[1], _resolved, _pair })
            {
                if (o != null) UnityEngine.Object.Destroy(o);
            }
            if (_direct3D12 && _natives[0] != IntPtr.Zero) FreeEyes12();
            _drawn[0] = _drawn[1] = _resolved = null;
            _pair = null;
            _natives[0] = _natives[1] = IntPtr.Zero;
            _width = _height = 0;
        }

        // A texture for both eyes side by side, on the device `like` is on. Zero, with the reason in the log, when Direct3D refuses it.
        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern IntPtr MakeEyes12(IntPtr like, int width, int height);

        // Once no frame on its way uses it.
        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void FreeEyes12();
    }
}
