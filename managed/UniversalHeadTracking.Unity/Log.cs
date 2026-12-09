// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Runtime.CompilerServices;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// The log Headstart reads, UniversalHeadTracking.&lt;exe stem&gt;.log beside the backend. The
    /// native bootstrap opened it and keeps it, and every line the host logs is written there
    /// through it, so the native side's own lines (the aim marker's overlay) land in the same
    /// file in order. Nothing is written before <see cref="Entry"/> starts.
    /// </summary>
    public static class Log
    {
        // Set only in the game: the test runner's runtime refuses to compile a call to an internal call.
        private static Action<string> _write;

        /// <summary>
        /// Whether the native bootstrap is a dev build (UHT_DEV_INPUT), whose lines a test reads:
        /// lines a release build writes at most once a minute come as often as they change there.
        /// </summary>
        public static bool DevBuild { get; private set; }

        internal static void Open()
        {
            _write = Write;
            DevBuild = NativeDevBuild() != 0;
        }

        /// <summary>
        /// What a game got of a feature, in the line every backend writes
        /// (native/common/src/feature_log.h) and Headstart lists for the game.
        /// </summary>
        public static void Feature(string name, string offBecause)
        {
            Line(offBecause == null ? "feature: " + name + " on" : "feature: " + name + " off: " + offBecause);
        }

        public static void Line(string message) => _write?.Invoke(message);

        private static void Write(string message) => Native(message);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void Native(string message);

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern int NativeDevBuild();
    }
}
