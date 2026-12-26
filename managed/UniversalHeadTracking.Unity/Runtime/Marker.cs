// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Reflection;
using System.Runtime.CompilerServices;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// The free look aim marker, drawn by native/unity over the game's swap chain
    /// (native/common aim_marker_overlay.h, cameraunlock-core's Direct3D 9, 11 and 12 overlays).
    /// The host hands it where the clean aim lands in the tracked view, the same point the
    /// reticle is moved to, and how opaque the aim mode draws it.
    /// </summary>
    internal static class Marker
    {
        private static bool _started;

        /// <summary>Once a process, from the main thread: tells the native side what the game draws with.</summary>
        public static void StartOnce()
        {
            if (_started) return;
            _started = true;
            // Not in the stubs the host builds against; there since Unity 5.
            PropertyInfo device = typeof(Application).Assembly.GetType("UnityEngine.SystemInfo")?.GetProperty("graphicsDeviceType", BindingFlags.Public | BindingFlags.Static)
                ?? throw new MissingMemberException("UnityEngine.SystemInfo", "graphicsDeviceType");
            Start(device.GetValue(null, null).ToString());
        }

        /// <summary>Once a frame: the aim in NDC (x right, y up) and the marker's opacity, 0 drawing none.</summary>
        public static void Show(bool visible, Vector2 ndc, float opacity)
        {
            if (_started) Publish(visible, ndc.x, ndc.y, opacity);
        }

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void Start(string graphicsDeviceType);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void Publish(bool visible, float ndcX, float ndcY, float opacity);
    }
}
