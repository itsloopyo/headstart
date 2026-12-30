// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Runtime.CompilerServices;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// The Unity host's RenderThread, done with what Unity 4 has. Its GL.IssuePluginEvent takes a number alone and calls
    /// the game's own plugins, so a clear of the depth stands in (native/unity marks9.h).
    /// </summary>
    internal static class RenderThread
    {
        // Unity 4 has no Texture2D.whiteTexture.
        private static Texture2D _texture;

        public static Action<IntPtr, int> Events(out string why)
        {
            why = null;
            if (Renderer() != "Direct3D9") why = "it draws with " + SystemInfo.graphicsDeviceVersion + ", and a Unity 4 game needs Direct3D 9 for that";
            else if (!Watch(AnyTexture())) why = "its Direct3D 9 device could not be hooked";
            return why == null ? Issue : (Action<IntPtr, int>)null;
        }

        /// <summary>The Direct3D texture of one of the game's textures, for the device it is on.</summary>
        public static IntPtr AnyTexture()
        {
            if (_texture == null) _texture = new Texture2D(4, 4, TextureFormat.ARGB32, false) { hideFlags = HideFlags.HideAndDontSave };
            return RenderTextures.Native(_texture);
        }

        private static void Issue(IntPtr call, int id) => GL.Clear(true, false, new Color(0f, 0f, 0f, 0f), Mark(call, id));

        // Unity 4 has no SystemInfo.graphicsDeviceType: "Direct3D 9.0c [nvd3dum.dll ...]".
        public static string Renderer()
        {
            string version = SystemInfo.graphicsDeviceVersion;
            return version.StartsWith("Direct3D 9", StringComparison.Ordinal) ? "Direct3D9"
                : version.StartsWith("Direct3D 11", StringComparison.Ordinal) ? "Direct3D11"
                : version;
        }

        // False, with the reason in the log, where it cannot be.
        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern bool Watch(IntPtr texture);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern float Mark(IntPtr call, int id);
    }
}
