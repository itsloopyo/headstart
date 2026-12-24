// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// Whether a picture for each eye is being drawn, and by whom: 3D or the inside of a VR headset. Both end each of
    /// their frames whether or not they drew in it, so an end by the one that does not draw is none.
    /// </summary>
    internal sealed class EyeDrawing
    {
        private static EyeDrawing _now;

        private readonly bool _inside;

        public EyeDrawing(bool inside) => _inside = inside;

        public static bool Any => _now != null;

        /// <summary>The player is inside the picture, with a headset on.</summary>
        public static bool Inside => _now != null && _now._inside;

        public void Begin() => _now = this;

        public void End()
        {
            if (_now == this) _now = null;
        }
    }
}
