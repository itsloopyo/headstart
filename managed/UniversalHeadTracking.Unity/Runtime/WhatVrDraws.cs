// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;

namespace UniversalHeadTracking.Unity.Runtime
{
    internal static class WhatVrDraws
    {
        /// <summary>
        /// The log's line on what a headset is shown. `views` are the cameras drawn for each eye and `hud` the HUD's, by
        /// name. `ours` says that the camera the head moves is one of `views`.
        /// </summary>
        // A module that draws the scene by hand can have views with no camera on the screen, as in R.E.P.O.
        public static string Line(List<string> views, List<string> hud, bool ours) =>
            views.Count == 0
                ? "vr: no camera draws a scene across the screen, so the picture is flat; the cameras: " + string.Join(", ", hud.ToArray())
                : !ours ? "vr: the scene is not drawn by the camera the head moves, so the picture is flat; what draws it: " + string.Join(", ", views.ToArray())
                : "vr: drawn for each eye: " + string.Join(", ", views.ToArray()) + "; the HUD's: " + (hud.Count == 0 ? "none" : string.Join(", ", hud.ToArray()));
    }
}
