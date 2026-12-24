// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Reflection;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>What of RenderTexture the stubs the host builds against lack.</summary>
    internal static class RenderTextures
    {
        private static readonly PropertyInfo Active = typeof(RenderTexture).GetProperty("active", BindingFlags.Public | BindingFlags.Static);

        /// <summary>QualitySettings.antiAliasing, the samples to a pixel of the game's own screen.</summary>
        public static readonly Func<int> AntiAliasing =
            (Func<int>)Delegate.CreateDelegate(typeof(Func<int>), typeof(QualitySettings).GetProperty("antiAliasing").GetGetMethod());

        /// <summary>Whether its Direct3D texture is there still.</summary>
        public static readonly Func<RenderTexture, bool> IsCreated =
            (Func<RenderTexture, bool>)Delegate.CreateDelegate(typeof(Func<RenderTexture, bool>), typeof(RenderTexture).GetMethod("IsCreated"));

        /// <summary>Has Unity bind the game's screen, and resolve the texture that was drawn into before.</summary>
        public static void BindScreen() => Active.SetValue(null, null, null);

        /// <summary>A texture to draw into, holding what would go to a monitor, and its Direct3D one.</summary>
        public static RenderTexture Make(int width, int height, int depthBits, int samples, out IntPtr native)
        {
            var made = (RenderTexture)Activator.CreateInstance(typeof(RenderTexture), width, height, depthBits);
            made.hideFlags = HideFlags.HideAndDontSave;
            if (samples > 1) typeof(RenderTexture).GetProperty("antiAliasing").SetValue(made, samples, null);
            // It has no Direct3D texture until it is created.
            typeof(RenderTexture).GetMethod("Create", Type.EmptyTypes).Invoke(made, null);
            native = Native(made);
            if (native == IntPtr.Zero) throw new InvalidOperationException("Unity made no texture of " + width + " x " + height);
            return made;
        }

        /// <summary>The Direct3D texture. Waits for the render thread.</summary>
        public static IntPtr Native(UnityEngine.Object texture) => (IntPtr)typeof(Texture).GetMethod("GetNativeTexturePtr", Type.EmptyTypes).Invoke(texture, null);
    }
}
