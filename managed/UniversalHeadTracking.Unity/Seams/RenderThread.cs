// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Reflection;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>Has a function of the native side called on Unity's render thread. The legacy host has its own.</summary>
    internal static class RenderThread
    {
        /// <summary>What calls a function with a number once all that was drawn before it is drawn, or null with why this Unity has none.</summary>
        public static Action<IntPtr, int> Events(out string why)
        {
            MethodInfo m = typeof(GL).GetMethod("IssuePluginEvent", new[] { typeof(IntPtr), typeof(int) });
            why = m == null ? "this Unity has no GL.IssuePluginEvent that takes a callback" : null;
            return m == null ? null : (Action<IntPtr, int>)Delegate.CreateDelegate(typeof(Action<IntPtr, int>), m);
        }

        /// <summary>The Direct3D texture of one of the game's textures, for the device it is on.</summary>
        public static IntPtr AnyTexture() => RenderTextures.Native(Texture2D.whiteTexture);

        /// <summary>What the game draws with, as SystemInfo.graphicsDeviceType names it.</summary>
        public static string Renderer() => Stereo.Property("SystemInfo", "graphicsDeviceType");
    }
}
