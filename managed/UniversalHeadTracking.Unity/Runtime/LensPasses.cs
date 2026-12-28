// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// Dark edges and coloured outlines that are a component of the camera's own and take one picture to another by
    /// themselves. Both are laid out round the middle of the picture, which in a headset is not where the eye looks.
    /// </summary>
    internal static class LensPasses
    {
        // Superliminal's ColorBleedAndCA is not one: only the camera behind the screen of its chess machine has it.
        private static readonly string[,] Passes =
        {
            { "Colorful.FastVignette", "OnRenderImage" },
            { "Colorful.ChromaticAberration", "OnRenderImage" },
            { "UnityStandardAssets.ImageEffects.VignetteAndChromaticAberration", "OnRenderImage" },
            // Painscreek has it with no namespace as well.
            { "VignetteAndChromaticAberration", "OnRenderImage" },
            // Tacoma draws it with a class of its own made from the first, whose drawing it has renamed.
            { "TacVignetteAndChromaticAberration", "OnRenderImage" },
        };

        /// <summary>The drawing methods of those that the game has.</summary>
        public static List<MethodInfo> In(Func<string, Type> types) => MotionBlurs.Among(Passes, types);
    }
}
