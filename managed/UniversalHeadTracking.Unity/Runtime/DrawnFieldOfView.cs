// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// The vertical field of view the tracked camera is drawn at, as native/unity-il2cpp's backend
    /// picks it: the swoop's flown one, else the [first_person] fov while the view is at the eye,
    /// else the camera's own. CameraRig puts the first two on the camera only while it renders, so
    /// between renders the camera's fieldOfView reads the game's.
    /// </summary>
    public static class DrawnFieldOfView
    {
        /// <param name="firstPersonFov">[first_person] fov, 0 when the profile gives none or has no [first_person].</param>
        public static float Of(float cameraFov, bool firstPersonView, double firstPersonFov, bool flying, float flownFov)
        {
            if (flying) return flownFov;
            if (firstPersonView && firstPersonFov > 0) return (float)firstPersonFov;
            return cameraFov;
        }

        /// <summary>
        /// The horizontal FOV, in degrees, of a view `verticalDeg` high on a width/height of `aspect`:
        /// tan(h/2) = tan(v/2) * aspect, as cameraunlock-core's fov::FromVertical works it out.
        /// </summary>
        public static double Horizontal(double verticalDeg, double aspect) =>
            2.0 * Math.Atan(Math.Tan(verticalDeg * Math.PI / 360.0) * aspect) * 180.0 / Math.PI;

        /// <summary>Whether the FOV drawn is first person's fixed one (PoseShaper.OwnFov) rather than the game camera's.</summary>
        public static bool Owned(bool firstPersonView, double firstPersonFov) => firstPersonView && firstPersonFov > 0;
    }
}
