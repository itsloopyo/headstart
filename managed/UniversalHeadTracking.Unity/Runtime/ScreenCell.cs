// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>A part of the screen in viewport units: 0 to 1, y up from the bottom, as Camera.rect takes it.</summary>
    public struct ScreenCell
    {
        public float X, Y, Width, Height;

        public ScreenCell(float x, float y, float width, float height)
        {
            X = x;
            Y = y;
            Width = width;
            Height = height;
        }
    }
}
