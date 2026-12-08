// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;

namespace UniversalHeadTracking.Unity.Pose
{
    /// <summary>
    /// How far the lean's collision holds the eye off a surface, and the near clip that keeps
    /// the near plane inside that. A turned head can put a corner of the near plane, not its
    /// centre, nearest a wall, and geometry inside the near plane is culled
    /// (easy-delivery-co-headtracking LeanTrace.cs:30), so a corner needs the margin.
    /// The near plane is brought in to fit inside the standoff, rather than the standoff grown
    /// out to the game's near plane: at Unity's 0.3 m near clip on a 32:9 picture the corner sat
    /// over a metre out, and every lean in a room stopped at walls the player's head was nowhere
    /// near (Gone Home, owner 2026-11-06).
    /// </summary>
    public static class LeanStandoff
    {
        public const float CornerMargin = 1.25f;

        /// <summary>How far a corner of the near plane is from the eye, per metre of near clip.</summary>
        /// <param name="tanH">Tangent of the horizontal half angle (0 for an orthographic camera).</param>
        /// <param name="tanV">Tangent of the vertical half angle.</param>
        public static float CornerPerNear(float tanH, float tanV) => (float)Math.Sqrt(1.0 + tanH * tanH + tanV * tanV);

        /// <summary>
        /// The standoff: the profile's radius, about where a head would touch the surface, or more
        /// only where the near clip cannot come in below `floorNear` (first person's own near clip,
        /// a profile's min_near_clip_m).
        /// </summary>
        public static float Standoff(float radius, float floorNear, float cornerPerNear) =>
            Math.Max(radius, Reach(floorNear, cornerPerNear));

        /// <summary>How far from the eye the corners of a near plane at `near` reach, margin included.</summary>
        public static float Reach(float near, float cornerPerNear) => near * cornerPerNear * CornerMargin;

        /// <summary>The near clip whose corners, margin included, reach exactly the standoff.</summary>
        public static float FitNear(float standoff, float cornerPerNear) => standoff / (cornerPerNear * CornerMargin);
    }
}
