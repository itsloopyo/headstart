// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// The games' effects that work out what a camera sees from its field of view, as though its lens were centred, and
    /// what they are to be told for one that is not.
    /// </summary>
    internal static class CentredLenses
    {
        /// <summary>The way to each corner of the picture, a row each, in the world's directions.</summary>
        public const string FogCorners = "_FrustumCornersWS";

        private static readonly string[,] Readers =
        {
            { "TheForestAtmosphere", "UpdateShaderParameters" },
            { "PlanetaryFogImageEffect", "OnRenderImage" },
            { "TacFogPostEffect", "OnRenderImage" },
            { "vgStylisticFog", "PrepareFogParameters" },
            { "vgDeferredGlobalFog", "PrepareFogParameters" },
        };

        /// <summary>The methods that hand what they worked out to a shader.</summary>
        public static List<MethodInfo> In(Func<string, Type> types)
        {
            var found = new List<MethodInfo>();
            for (int i = 0; i < Readers.GetLength(0); i++)
            {
                foreach (MethodInfo m in types(Readers[i, 0])?.GetMethods(BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly) ?? new MethodInfo[0])
                {
                    if (m.Name == Readers[i, 1]) found.Add(m);
                }
            }
            return found;
        }

        /// <summary>
        /// How far to the right and up a corner of a lens's picture is, per metre ahead. The corners go from the upper left
        /// one clockwise, as FogCorners has them. The rest are of the projection, by OpenGL's conventions.
        /// </summary>
        public static void Corner(int corner, float m00, float m02, float m11, float m12, out float right, out float up)
        {
            right = ((corner == 1 || corner == 2 ? 1f : -1f) + m02) / m00;
            up = ((corner < 2 ? 1f : -1f) + m12) / m11;
        }
    }
}
