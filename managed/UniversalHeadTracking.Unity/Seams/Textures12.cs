// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// Pictures for the native side on Direct3D 12. Only the engine knows what state a texture of its own is in, so
    /// it copies them itself, into textures the native side made that need no state.
    /// </summary>
    internal static class Textures12
    {
        private delegate void CopyRegion(RenderTexture from, int fromElement, int fromMip, int x, int y, int width, int height, Texture2D to, int toElement, int toMip, int toX, int toY);
        private delegate Texture2D WrapNative(int width, int height, TextureFormat format, bool mips, bool linear, IntPtr native);

        private static readonly CopyRegion Region = RenderTextures.Bind<CopyRegion>(typeof(Texture2D).Assembly.GetType("UnityEngine.Graphics"), "CopyTexture");
        private static readonly WrapNative External = RenderTextures.Bind<WrapNative>(typeof(Texture2D), "CreateExternalTexture");

        /// <summary>Whether this Unity can do both.</summary>
        public static bool Exist => Region != null && External != null;

        /// <summary>Unity's hold on a texture the native side made. Zero is one that Direct3D refused.</summary>
        public static Texture2D Wrap(IntPtr native, int width, int height)
        {
            if (native == IntPtr.Zero) throw new InvalidOperationException("Direct3D 12 refused a texture of " + width + " x " + height);
            Texture2D t = External(width, height, TextureFormat.RGBA32, false, false, native);
            t.hideFlags = HideFlags.HideAndDontSave;
            return t;
        }

        /// <summary>All of `from`, which has one sample to a pixel, to `left` pixels from the left edge of `to`.</summary>
        public static void Copy(RenderTexture from, int width, int height, Texture2D to, int left) => Region(from, 0, 0, 0, 0, width, height, to, 0, 0, left, 0);
    }
}
