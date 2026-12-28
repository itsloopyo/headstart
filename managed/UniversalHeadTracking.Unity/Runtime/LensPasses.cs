// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// What a camera's lens and film do to a picture, as components of the camera's own that take one picture to
    /// another by themselves. Dark edges and coloured outlines are laid out round the middle of the picture, which in a
    /// headset is not where the eye looks. The player's own eyes focus, and film grain differs from eye to eye.
    /// None of those here does the picture's tone mapping or sets anything for the game's other shaders.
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
            { "UnityStandardAssets.ImageEffects.DepthOfField", "OnRenderImage" },
            { "UnityStandardAssets.ImageEffects.DepthOfFieldDeprecated", "OnRenderImage" },
            { "TacDepthOfField", "OnRenderImage" },
            // Tacoma's TacNoiseAndGrain is not one: the grain comes and goes with its recordings, as part of the story.
            { "UnityStandardAssets.ImageEffects.NoiseAndGrain", "OnRenderImage" },
        };

        /// <summary>The drawing methods of those that the game has.</summary>
        public static List<MethodInfo> In(Func<string, Type> types) => MotionBlurs.Among(Passes, types);
    }
}
