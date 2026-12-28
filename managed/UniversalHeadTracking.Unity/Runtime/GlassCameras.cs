// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

namespace UniversalHeadTracking.Unity.Runtime
{
    internal static class GlassCameras
    {
        /// <summary>
        /// Whether a camera draws a part of what is seen through a glass: the world and what lies behind it. The gun in the
        /// player's hands (`held`), and what another camera lays over the picture, stand between the eye and the glass.
        /// `headed` is whether the camera goes where the head goes, and `world` is the depth of the one the head moves.
        /// </summary>
        public static bool Draws(bool orthographic, bool held, bool headed, bool first, float depth, float world) =>
            !orthographic && !held && (first || headed && depth < world);
    }
}
