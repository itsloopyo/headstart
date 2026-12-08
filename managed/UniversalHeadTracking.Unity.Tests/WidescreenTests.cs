// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class WidescreenTests
    {
        // Unity's fieldOfView is vertical, so at 60 degrees high a 1440 pixel high 16:9, 21:9 and
        // 32:9 screen is drawn this wide (Hor+), and a square one at the same 60.
        [Theory]
        [InlineData(2560, 1440, 91.4928)]
        [InlineData(3440, 1440, 108.1124)]
        [InlineData(5120, 1440, 128.0549)]
        [InlineData(1440, 1440, 60.0)]
        public void A_wider_screen_is_drawn_wider_at_the_same_height(int width, int height, double horizontal)
        {
            Assert.Equal(horizontal, DrawnFieldOfView.Horizontal(60, (double)width / height), 3);
        }

        // The game's bars go only over a camera that draws the whole screen at 16:9, 21:9 and 32:9.
        [Theory]
        [InlineData(2560, 1440)]
        [InlineData(3440, 1440)]
        [InlineData(5120, 1440)]
        public void The_bars_go_over_a_camera_that_draws_the_whole_screen(int width, int height)
        {
            Assert.True(WholeScreen.Drawn(width, height, width, height, false));
        }

        // A 16:9 picture in the middle of a 21:9 or 32:9 screen (Blue Prince's play camera draws
        // 2560x1440 of 5120x1440), in a band across 16:10, or into a texture: the bars stay.
        [Theory]
        [InlineData(3440, 1440, 2560, 1440, false)]
        [InlineData(5120, 1440, 2560, 1440, false)]
        [InlineData(2560, 1600, 2560, 1440, false)]
        [InlineData(5120, 1440, 5120, 1440, true)]
        [InlineData(0, 0, 0, 0, false)]
        public void The_bars_stay_over_a_camera_held_to_a_part_or_a_texture(int screenW, int screenH, int cameraW, int cameraH, bool texture)
        {
            Assert.False(WholeScreen.Drawn(screenW, screenH, cameraW, cameraH, texture));
        }
    }
}
