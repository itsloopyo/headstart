// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

namespace UniversalHeadTracking.Unity
{
    /// <summary>How this Unity's UI leaves its cover in a picture's alpha, as the Unity host's UiBlend has it.</summary>
    internal static class UiBlend
    {
        // OnGUI's own shaders, all the UI Unity 4 has, blend colour and alpha alike by (source alpha, 1 - source alpha).
        public static bool AlphaSquared() => true;
    }
}
