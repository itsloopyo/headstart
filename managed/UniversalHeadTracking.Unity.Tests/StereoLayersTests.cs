// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class StereoLayersTests
    {
        private static StereoLayers Of(float[] depths, params bool[] flat) => StereoLayers.Of(depths, flat);

        [Fact]
        public void The_picture_is_taken_after_the_last_camera_with_depth_and_before_the_huds()
        {
            StereoLayers l = Of(new[] { -1f, 0f, 1f, 5f }, false, false, true, true);
            Assert.Equal(2, l.Scene);
            Assert.InRange(l.SplitDepth, 0.0001f, 0.9999f);
        }

        [Fact]
        public void With_no_hud_camera_the_picture_is_taken_after_every_camera()
        {
            StereoLayers l = Of(new[] { 0f, 3f }, false, false);
            Assert.Equal(2, l.Scene);
            Assert.True(l.SplitDepth > 3f);
        }

        [Fact]
        public void A_flat_camera_under_one_with_depth_is_part_of_the_scene()
        {
            StereoLayers l = Of(new[] { -5f, 0f, 1f }, true, false, true);
            Assert.Equal(2, l.Scene);
        }

        [Fact]
        public void A_game_drawn_by_flat_cameras_alone_has_no_scene()
        {
            Assert.Equal(0, Of(new[] { 0f, 1f }, true, true).Scene);
            Assert.Equal(0, Of(new float[0]).Scene);
        }

        [Fact]
        public void A_hud_camera_level_with_the_scene_is_drawn_with_it()
        {
            StereoLayers l = Of(new[] { 0f, 0f, 2f }, false, true, true);
            Assert.Equal(2, l.Scene);
            Assert.InRange(l.SplitDepth, 0.0001f, 1.9999f);
            StereoLayers all = Of(new[] { 0f, 0f }, false, true);
            Assert.Equal(2, all.Scene);
            Assert.True(all.SplitDepth > 0f);
        }

        [Fact]
        public void A_hud_camera_under_one_with_depth_goes_over_it()
        {
            // The Forest: the world, the HUD, the prompts that stand in the world.
            Assert.Equal(1, StereoLayers.HudUnderScene(new[] { 0f, 1f, 2f }, new[] { false, true, false }, out float over));
            Assert.True(over > 2f);
            // Under a HUD camera that is over the scene already.
            Assert.Equal(1, StereoLayers.HudUnderScene(new[] { 0f, 1f, 2f, 3f }, new[] { false, true, false, true }, out over));
            Assert.InRange(over, 2.0001f, 2.9999f);
            // The last of two, so that the first goes under it in its turn.
            Assert.Equal(2, StereoLayers.HudUnderScene(new[] { 0f, 1f, 2f, 3f }, new[] { false, true, true, false }, out over));
        }

        [Fact]
        public void A_background_or_a_hud_over_everything_stays_where_it_is()
        {
            Assert.Equal(-1, StereoLayers.HudUnderScene(new[] { -1f, 0f, 1f }, new[] { true, false, false }, out _));
            Assert.Equal(-1, StereoLayers.HudUnderScene(new[] { 0f, 1f }, new[] { false, true }, out _));
            Assert.Equal(-1, StereoLayers.HudUnderScene(new[] { 0f, 1f }, new[] { true, true }, out _));
            Assert.Equal(-1, StereoLayers.HudUnderScene(new float[0], new bool[0], out _));
            // Level with a camera with depth, which may draw before it or after.
            Assert.Equal(-1, StereoLayers.HudUnderScene(new[] { 0f, 0f, 1f }, new[] { false, true, false }, out _));
            Assert.Equal(-1, StereoLayers.HudUnderScene(new[] { 0f, 1f, 1f }, new[] { false, true, false }, out _));
        }

        // No float lies between the two, so no camera of ours can draw between them.
        [Fact]
        public void Depths_a_rounding_step_apart_count_as_level()
        {
            float next = 1.00000011920928955f;
            Assert.Equal(2, Of(new[] { 1f, next }, false, true).Scene);
        }

        [Fact]
        public void The_uis_alpha_is_told_from_half_cover_and_anything_else_is_refused()
        {
            Assert.True(StereoLayers.CoverSquared(64 / 255f));
            Assert.False(StereoLayers.CoverSquared(128 / 255f));
            Assert.Throws<System.InvalidOperationException>(() => StereoLayers.CoverSquared(0f));
            Assert.Throws<System.InvalidOperationException>(() => StereoLayers.CoverSquared(1f));
        }
    }
}
