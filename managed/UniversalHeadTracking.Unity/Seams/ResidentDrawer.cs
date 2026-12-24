// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Reflection;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// Unity 6's GPU Resident Drawer draws meshes by a record of its own of where each one is. It brings that up to date
    /// once a frame, before the eyes are drawn, so what has moved for an eye since is drawn where it was: PEAK's left
    /// eye had the fog where the right one needs it.
    /// </summary>
    internal static class ResidentDrawer
    {
        /// <summary>Brings its record up to date, and does nothing while the game has it off. Null in a Unity without it.</summary>
        public static Action Refresher(Type drawer)
        {
            if (drawer == null) return null;
            MethodInfo step = drawer.GetMethod("PostPostLateUpdateStatic", BindingFlags.Static | BindingFlags.Public | BindingFlags.NonPublic, null, Type.EmptyTypes, null);
            if (step != null) return (Action)Delegate.CreateDelegate(typeof(Action), step);
            Log.Line("vr: this Unity's GPU Resident Drawer has no step to say what moved, so what a game lays over each eye by itself may be in the wrong place");
            return null;
        }
    }
}
