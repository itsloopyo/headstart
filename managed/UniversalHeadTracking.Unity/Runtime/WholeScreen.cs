// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

namespace UniversalHeadTracking.Unity.Runtime
{
    public static class WholeScreen
    {
        /// <summary>
        /// Whether a camera draws the whole screen: into the window, not a texture, at the screen's
        /// own size. Only then is the picture under bars the game draws itself the camera's, so that
        /// turning them off shows more of it; over a camera held to a part of the screen they hide
        /// what it leaves undrawn.
        /// </summary>
        public static bool Drawn(int screenW, int screenH, int cameraW, int cameraH, bool texture) =>
            !texture && screenW > 0 && screenH > 0 && cameraW == screenW && cameraH == screenH;
    }
}
