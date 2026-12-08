// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using UniversalHeadTracking.Unity.Profiles;

namespace UniversalHeadTracking.Unity
{
    /// <summary>The profile keys the Unity 4 host cannot do, refused when the profile loads rather than left undone.</summary>
    internal static class Unity4
    {
        /// <summary>The modules built into the Unity 4 host (its Modules folder).</summary>
        public static readonly string[] Modules = { "unity.tesla.movie_fit" };

        /// <summary>Why the Unity 4 host refuses <paramref name="profile"/>, or null when it can run it.</summary>
        public static string Refusal(Profile profile)
        {
            string where = profile.Source + ": ";
            if (profile.Apply.PoseFirst)
                return where + "[apply] pose_first: the Unity 4 host has no Camera.onPreCull to put the pose ahead of; the pose goes on from a component on the camera, among the camera's own scripts";
            if (profile.Reticle != null && profile.Reticle.UiCamera == null && (profile.Reticle.Elements.Count > 0 || profile.Reticle.Placed.Count > 0))
                return where + "[reticle] elements and placed without ui_camera are uGUI, which the Unity 4 host does not have (it is built against Unity 4.3)";
            if (profile.Hide != null)
                return where + "[hide] keeps the hidden parts' shadows with Renderer.shadowCastingMode, which Unity 4.3 does not have";
            foreach (ModuleEntry m in profile.Modules)
            {
                if (Array.IndexOf(Modules, m.Name) < 0)
                    return where + "[[module]] " + m.Name + ": the Unity 4 host has only " + string.Join(", ", Modules);
            }
            return null;
        }
    }
}
