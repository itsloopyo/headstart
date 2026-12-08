// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class ScreenOffsetTests
    {
        [Fact]
        public void A_full_screen_view_moves_half_the_screen_per_ndc_unit()
        {
            ScreenOffset.Pixels(1f, 1f, 1920, 1080, 0.5f, -0.25f, out float x, out float y);
            Assert.Equal(480f, x, 3);
            Assert.Equal(-135f, y, 3);
        }

        [Fact]
        public void A_quarter_view_moves_within_its_own_quarter()
        {
            // One of four players: half the width and half the height of the screen.
            ScreenOffset.Pixels(0.5f, 0.5f, 1920, 1080, 1f, 1f, out float x, out float y);
            Assert.Equal(480f, x, 3);
            Assert.Equal(270f, y, 3);
        }

        [Fact]
        public void The_centre_does_not_move()
        {
            ScreenOffset.Pixels(0.5f, 1f, 1280, 720, 0f, 0f, out float x, out float y);
            Assert.Equal(0f, x, 3);
            Assert.Equal(0f, y, 3);
        }

        [Fact]
        public void A_view_off_the_screen_centre_is_offset_from_the_screen_centre_by_its_own_centre()
        {
            // The right half of a 1920x1080 screen: its centre is 480 right of the screen's.
            ScreenOffset.FromScreenCentre(0.5f, 0f, 0.5f, 1f, 1920, 1080, 0f, 0f, out float x, out float y);
            Assert.Equal(480f, x, 3);
            Assert.Equal(0f, y, 3);
            // The bottom left quarter, at its own top right corner: the screen's centre.
            ScreenOffset.FromScreenCentre(0f, 0f, 0.5f, 0.5f, 1920, 1080, 1f, 1f, out x, out y);
            Assert.Equal(0f, x, 3);
            Assert.Equal(0f, y, 3);
        }

        [Fact]
        public void A_whole_screen_view_offsets_as_pixels_do()
        {
            ScreenOffset.FromScreenCentre(0f, 0f, 1f, 1f, 5120, 1440, 0.5f, -0.25f, out float x, out float y);
            Assert.Equal(1280f, x, 3);
            Assert.Equal(-180f, y, 3);
        }

        [Fact]
        public void A_canvas_offset_is_carried_into_a_scaled_parent()
        {
            // 1920x1080 canvas units at scale factor 2, the parent a panel at half scale (lossy 1).
            Assert.True(ScreenOffset.OnCanvas(0.5f, -0.5f, 1920f, 1080f, 2f, 2f, 1f, 1f, out float x, out float y));
            Assert.Equal(960f, x, 3);
            Assert.Equal(-540f, y, 3);
            // A parent at the canvas's scale moves in the canvas's own units.
            Assert.True(ScreenOffset.OnCanvas(0.5f, -0.5f, 1920f, 1080f, 2f, 2f, 2f, 2f, out x, out y));
            Assert.Equal(480f, x, 3);
            Assert.Equal(-270f, y, 3);
            Assert.False(ScreenOffset.OnCanvas(1f, 1f, 1920f, 1080f, 1f, 1f, 0f, 1f, out _, out _));
        }
    }
}
