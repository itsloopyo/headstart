// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class StereoLayersTests
    {
        // A camera at 60 degrees up and down and 16:9 fills this much of the world 5 ahead of it, and a canvas there with it.
        [Theory]
        [InlineData(60f, 5f)]
        [InlineData(90f, 0.02f)]
        public void A_canvas_tells_the_lens_it_was_laid_out_by(float fov, float reach)
        {
            float up = 1f / (float)Math.Tan(fov * Math.PI / 360), across = up * 9f / 16f;
            Assert.Equal(across, StereoLayers.LensOfCanvas(2f * reach / across, reach), 4);
        }

        // Outer Wilds' marks went off the ship as soon as GameFov was set, as they were placed by the game's own.
        [Fact]
        public void Marks_on_the_HUD_are_placed_by_the_players_field_of_view()
        {
            Assert.True(StereoLayers.LensAtGameFov(drawn: false, onHud: true));
            Assert.True(StereoLayers.LensAtGameFov(drawn: true, onHud: false));
            Assert.False(StereoLayers.LensAtGameFov(drawn: false, onHud: false));
        }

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

        private static readonly ScreenCell Whole = new ScreenCell(0f, 0f, 1f, 1f);
        private static readonly ScreenCell LeftHalf = new ScreenCell(0f, 0f, 0.5f, 1f), RightHalf = new ScreenCell(0.5f, 0f, 0.5f, 1f);
        private static readonly ScreenCell TopHalf = new ScreenCell(0f, 0.5f, 1f, 0.5f), BottomHalf = new ScreenCell(0f, 0f, 1f, 0.5f);

        [Fact]
        public void Two_players_views_are_not_one_picture()
        {
            Assert.False(StereoLayers.OnePicture(new[] { LeftHalf, RightHalf }));
            Assert.False(StereoLayers.OnePicture(new[] { TopHalf, BottomHalf }));
            Assert.False(StereoLayers.OnePicture(new[] { Whole, LeftHalf, RightHalf }));
            Assert.False(StereoLayers.OnePicture(new[] { Whole, RightHalf }));
            // Four, and three side by side, of whom one is in the middle.
            Assert.False(StereoLayers.OnePicture(new[] { new ScreenCell(0f, 0f, 0.5f, 0.5f), new ScreenCell(0.5f, 0f, 0.5f, 0.5f),
                new ScreenCell(0f, 0.5f, 0.5f, 0.5f), new ScreenCell(0.5f, 0.5f, 0.5f, 0.5f) }));
            Assert.False(StereoLayers.OnePicture(new[] { new ScreenCell(0f, 0f, 1f / 3f, 1f), new ScreenCell(1f / 3f, 0f, 1f / 3f, 1f),
                new ScreenCell(2f / 3f, 0f, 1f / 3f, 1f) }));
            Assert.False(StereoLayers.OnePicture(new ScreenCell[0]));
        }

        [Fact]
        public void Views_one_above_another_have_depth_and_views_side_by_side_have_none()
        {
            // Takelings House Party: the VR player's camera under two players' views.
            Assert.True(StereoLayers.Stacked(new[] { Whole, TopHalf, BottomHalf }));
            Assert.True(StereoLayers.Stacked(new[] { TopHalf, BottomHalf }));
            Assert.False(StereoLayers.Stacked(new[] { LeftHalf, RightHalf }));
            Assert.False(StereoLayers.Stacked(new[] { Whole, LeftHalf, RightHalf }));
            Assert.False(StereoLayers.Stacked(new[] { TopHalf, new ScreenCell(0f, 0f, 0.5f, 0.5f), new ScreenCell(0.5f, 0f, 0.5f, 0.5f) }));
            // Beside a map that is no camera's with depth.
            Assert.False(StereoLayers.Stacked(new[] { new ScreenCell(0f, 0.5f, 0.5f, 0.5f), new ScreenCell(0f, 0f, 0.5f, 0.5f) }));
            Assert.False(StereoLayers.Stacked(new ScreenCell[0]));
        }

        [Fact]
        public void Black_bars_and_a_mirror_in_a_corner_leave_one_picture()
        {
            var barred = new ScreenCell(0f, 0.1f, 1f, 0.8f);
            Assert.True(StereoLayers.OnePicture(new[] { Whole, Whole }));
            Assert.True(StereoLayers.OnePicture(new[] { barred, barred }));
            Assert.True(StereoLayers.OnePicture(new[] { Whole, barred }));
            Assert.True(StereoLayers.OnePicture(new[] { new ScreenCell(0.125f, 0f, 0.75f, 1f) }));
            Assert.True(StereoLayers.OnePicture(new[] { Whole, new ScreenCell(0.05f, 0.7f, 0.2f, 0.2f), new ScreenCell(0.75f, 0.7f, 0.2f, 0.2f) }));
            Assert.True(StereoLayers.OnePicture(new[] { Whole, new ScreenCell(0.7f, 0.7f, 0.25f, 0.2f) }));
        }

        [Fact]
        public void The_second_eye_stands_so_that_the_screen_and_the_horizon_come_out_where_the_player_set_them()
        {
            // What a camera `across` sees at `distance` moves over the whole picture, as a share of its width.
            float Seen(float move, float across, float width, float distance) => move * across / distance / 2f * width;
            foreach (float width in new[] { 1f, 0.25f })
            {
                float move = StereoLayers.EyeMove(false, 1.2f, width, 0.02f, 1.5f, 0f);
                Assert.Equal(0.02f, Seen(move, 1.2f, width, 1.5f), 5);
                Assert.Equal(0.01f, Seen(move, 1.2f, width, 3f), 5);
                Assert.Equal(Seen(move, 1.2f, width, 1.5f), StereoLayers.LevelWithScreen(1.2f, move, 1.5f) / 2f * width, 5);
            }
            // The picture's own shift takes the horizon's share off again, which leaves a flat camera's at the HUD's.
            float flat = StereoLayers.EyeMove(true, 0.3f, 1f, 0.02f, 1.5f, 0.005f);
            Assert.Equal(0.005f, 0.02f - Seen(flat, 0.3f, 1f, 1f), 5);
            // A canvas of the scene's own camera, held where the HUD is however near to the camera the game has it.
            foreach (float reach in new[] { 0.2f, 1.5f })
            {
                float eye = StereoLayers.EyeMove(false, 1.2f, 0.5f, 0.02f, 1.5f, 0.005f), canvas = StereoLayers.CanvasMove(false, 1.2f, 0.5f, 0.02f, 1.5f, 0.005f, reach);
                Assert.Equal(0.005f, 0.02f - Seen(eye - canvas, 1.2f, 0.5f, reach), 5);
            }
            Assert.Equal(0f, StereoLayers.CanvasMove(false, 1.2f, 0.5f, 0.02f, 1.5f, 0.005f, 100f));
            Assert.Equal(0f, StereoLayers.CanvasMove(true, 0.3f, 1f, 0.02f, 1.5f, 0.005f, 1f));
        }

        [Fact]
        public void A_flat_part_of_a_picture_that_leaves_the_screens_sides_black_goes_where_a_flat_camera_would()
        {
            foreach (float width in new[] { 1f, 0.5f })
            {
                // On the screen: the whole picture goes by the horizon, and this back over its own picture.
                float back = StereoLayers.FlatMove(width, 0.02f, 0.005f) / 2f * width;
                Assert.Equal(0.005f, 0.02f + back, 5);
            }
        }

        [Fact]
        public void What_leaves_the_picture_is_cut_off()
        {
            void Is(int own, int whole, float at, int from, int to, int length)
            {
                StereoLayers.Clip(own, whole, at, out int f, out int t, out int l);
                Assert.Equal(new[] { from, to, length }, new[] { f, t, l });
            }
            Is(800, 800, 0f, 0, 0, 800);
            Is(800, 1032, 0f, 0, 116, 800);
            Is(800, 800, -0.04f, 16, 0, 784);
            Is(800, 800, 0.04f, 0, 16, 784);
            // Smaller than what goes on it, as in a narrow headset's picture.
            Is(800, 600, 0f, 100, 0, 600);
            StereoLayers.Clip(800, 800, 2.5f, out _, out _, out int none);
            Assert.True(none <= 0);
        }

        // No float lies between the two, so no camera of ours can draw between them.
        [Fact]
        public void Depths_a_rounding_step_apart_count_as_level()
        {
            float next = 1.00000011920928955f;
            Assert.Equal(2, Of(new[] { 1f, next }, false, true).Scene);
        }

        [Fact]
        public void A_temporal_choice_is_told_by_name_and_one_that_is_not_stands_in()
        {
            Assert.True(StereoLayers.TemporalChoice("TemporalAntiAliasing"));
            Assert.True(StereoLayers.TemporalChoice("STP"));
            Assert.False(StereoLayers.TemporalChoice("FSR"));
            Assert.Equal("SubpixelMorphologicalAntiAliasing", StereoLayers.InsteadOf(new[] { "None", "FastApproximateAntialiasing", "SubpixelMorphologicalAntiAliasing", "TemporalAntiAliasing" }));
            Assert.Equal("Auto", StereoLayers.InsteadOf(new[] { "Auto", "Linear", "Point", "FSR", "STP" }));
            Assert.Equal("None", StereoLayers.InsteadOf(new[] { "None", "TemporalAntialiasing" }));
        }

        // UnityEngine.RenderingPath: -1 is UsePlayerSettings, 1 Forward and 3 DeferredShading.
        [Fact]
        public void A_rendering_path_of_the_cameras_own_keeps_HDRPs_second_picture_off_the_screen()
        {
            Assert.False(StereoLayers.DrawsAside(-1));
            Assert.True(StereoLayers.DrawsAside(1));
            Assert.True(StereoLayers.DrawsAside(3));
        }

        [Fact]
        public void The_uis_alpha_is_told_from_half_cover_and_anything_else_is_refused()
        {
            Assert.True(StereoLayers.CoverSquared(64 / 255f));
            Assert.False(StereoLayers.CoverSquared(128 / 255f));
            Assert.Throws<System.InvalidOperationException>(() => StereoLayers.CoverSquared(0f));
            Assert.Throws<System.InvalidOperationException>(() => StereoLayers.CoverSquared(1f));
        }

        [Fact]
        public void Easing_goes_the_same_way_however_the_time_is_cut()
        {
            Assert.Equal(1f, StereoLayers.Eased(1f, 0.4f, 12f, 0f));
            float once = StereoLayers.Eased(1f, 0.4f, 12f, 0.1f);
            Assert.InRange(once, 0.4f, 1f);
            Assert.Equal(once, StereoLayers.Eased(StereoLayers.Eased(1f, 0.4f, 12f, 0.03f), 0.4f, 12f, 0.07f), 5);
            Assert.Equal(0.4f, StereoLayers.Eased(1f, 0.4f, 12f, 5f), 5);
        }

        // A lens is given by where its picture's edges are, per metre ahead.
        private static float Scale(float low, float high) => 2f / (high - low);
        private static float Shift(float low, float high) => (high + low) / (high - low);

        [Theory]
        [InlineData(-1f, 1f)]
        [InlineData(-0.9f, 0.6f)]
        [InlineData(-0.2f, 1.3f)]
        public void The_low_edge_of_a_lens_is_where_it_was_made_to_be(float low, float high) =>
            Assert.Equal(-low, StereoLayers.LowEdge(Scale(low, high), Shift(low, high)), 5);

        [Theory]
        [InlineData(-1f, 1f)]
        [InlineData(-0.9f, 0.6f)]
        [InlineData(-0.2f, 1.3f)]
        public void The_middle_of_a_lens_is_halfway_between_its_edges(float low, float high) =>
            Assert.Equal((low + high) / 2f, StereoLayers.Middle(Scale(low, high), Shift(low, high)), 5);

        // The head leans to the right of a panel, which it then sees further to its left than to its right.
        [Fact]
        public void A_mark_placed_for_a_centred_lens_is_taken_to_the_same_direction_through_the_other()
        {
            const float low = -0.5f, high = 0.3f, tan = 0.5f;
            float scale = Scale(low, high), shift = Shift(low, high);
            Assert.Equal(0.25f, StereoLayers.FromCentred(0f, tan, scale, shift), 5);
            Assert.Equal(-1f, StereoLayers.FromCentred(low / tan, tan, scale, shift), 5);
            Assert.Equal(1f, StereoLayers.FromCentred(high / tan, tan, scale, shift), 5);
            Assert.Equal(0.4f, StereoLayers.FromCentred(0.4f, tan, Scale(-tan, tan), Shift(-tan, tan)), 5);
        }
    }
}
