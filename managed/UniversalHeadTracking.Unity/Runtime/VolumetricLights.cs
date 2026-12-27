// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Reflection;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// The public volumetric lights for the built-in pipeline, which games have as VolumetricLight on each lamp and
    /// VolumetricLightRenderer on the camera.
    /// </summary>
    internal static class VolumetricLights
    {
        /// <summary>The near clip they draw with, whatever the camera's is.</summary>
        public const float Near = 0.01f;

        /// <summary>Where a lamp is handed the camera's renderer and the matrix its haze is drawn by. Null in a game
        /// without them, and for a class that merely has the same name.</summary>
        public static MethodInfo In(Func<string, Type> types)
        {
            MethodInfo m = types("VolumetricLight")?.GetMethod("VolumetricLightRenderer_PreRenderEvent",
                BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly);
            ParameterInfo[] takes = m?.GetParameters();
            return takes != null && takes.Length == 2 && takes[0].ParameterType.Name == "VolumetricLightRenderer" && takes[1].ParameterType.Name == "Matrix4x4" ? m : null;
        }

        /// <summary>The two entries of a projection, by OpenGL's conventions, that say its clip distances.</summary>
        public static void DepthOf(float near, float far, out float m22, out float m23)
        {
            m22 = -(far + near) / (far - near);
            m23 = -2f * far * near / (far - near);
        }
    }
}
