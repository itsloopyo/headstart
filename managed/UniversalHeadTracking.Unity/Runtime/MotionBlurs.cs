// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// Motion blur that is a component of the camera's own and takes one picture to another by itself. In a headset
    /// it smears the whole view whenever the head turns: Firewatch's Amplify Motion took a picture turning at 120
    /// degrees a second to an eighth of its sharpness across the turn.
    /// </summary>
    internal static class MotionBlurs
    {
        // Amplify Motion can hand its work to a component on another camera, which calls PostProcess too.
        private static readonly string[,] Passes =
        {
            { "AmplifyMotionEffectBase", "PostProcess" },
            { "UnityStandardAssets.ImageEffects.CameraMotionBlur", "OnRenderImage" },
            { "UnityStandardAssets.ImageEffects.MotionBlur", "OnRenderImage" },
            // The same two in games that have them with no namespace, such as Superliminal.
            { "CameraMotionBlur", "OnRenderImage" },
            { "MotionBlur", "OnRenderImage" },
            // Tacoma blurs with a class of its own made from CameraMotionBlur.
            { "TacCameraMotionBlur", "OnRenderImage" },
        };

        /// <summary>The blurring methods of those that the game has. One without its method blurs nothing: Tacoma's
        /// CameraMotionBlur has it renamed, so that Unity never calls it. A class that merely
        /// has the same name is left alone too.</summary>
        public static List<MethodInfo> In(Func<string, Type> types) => Among(Passes, types);

        internal static List<MethodInfo> Among(string[,] passes, Func<string, Type> types)
        {
            var found = new List<MethodInfo>();
            for (int i = 0; i < passes.GetLength(0); i++)
            {
                MethodInfo pass = types(passes[i, 0])?.GetMethod(passes[i, 1], BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly);
                if (pass != null && TakesOnePictureToAnother(pass)) found.Add(pass);
            }
            return found;
        }

        private static bool TakesOnePictureToAnother(MethodInfo pass)
        {
            ParameterInfo[] takes = pass.GetParameters();
            return takes.Length == 2 && takes[0].ParameterType.Name == "RenderTexture" && takes[1].ParameterType.Name == "RenderTexture";
        }
    }
}
