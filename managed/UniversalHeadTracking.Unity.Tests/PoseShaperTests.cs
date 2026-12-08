// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using CameraUnlock.Core.Ads;
using UniversalHeadTracking.Unity.Pose;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class PoseShaperTests
    {
        private static HeadPose Pose() => new HeadPose { Yaw = 20, Pitch = 10, Roll = 5, X = 0.1f, Y = 0.05f, Z = 0.02f };

        [Fact]
        public void Eases_on_over_400_ms_and_off_again()
        {
            var s = new PoseShaper { Zoom = false };
            HeadPose h = Pose();
            Assert.True(s.Shape(ref h, true, false, 60, 0.0, 0));
            Assert.Equal(0f, h.Yaw);
            h = Pose();
            s.Shape(ref h, true, false, 60, 0.2, 200);
            Assert.Equal(10f, h.Yaw, 3);
            h = Pose();
            s.Shape(ref h, true, false, 60, 0.3, 500);
            Assert.Equal(20f, h.Yaw);

            h = Pose();
            Assert.True(s.Shape(ref h, false, false, 60, 0.0, 500));
            Assert.Equal(20f, h.Yaw);
            h = Pose();
            Assert.True(s.Shape(ref h, false, false, 60, 0.2, 700));
            Assert.Equal(10f, h.Yaw, 3);
            h = Pose();
            Assert.False(s.Shape(ref h, false, false, 60, 0.2, 900));
        }

        [Fact]
        public void A_gate_that_opens_mid_ease_off_eases_back_on_from_where_the_view_is()
        {
            var s = new PoseShaper { Zoom = false };
            HeadPose h = Pose();
            s.Shape(ref h, true, false, 60, 0.0, 0);
            h = Pose();
            s.Shape(ref h, true, false, 60, 0.5, 500);
            h = Pose();
            s.Shape(ref h, false, false, 60, 0.0, 500);
            h = Pose();
            s.Shape(ref h, false, false, 60, 0.2, 700);
            Assert.Equal(10f, h.Yaw, 3);
            h = Pose();
            s.Shape(ref h, true, false, 60, 0.0, 700);
            Assert.Equal(10f, h.Yaw, 3);
            h = Pose();
            s.Shape(ref h, true, false, 60, 0.5, 1200);
            Assert.Equal(20f, h.Yaw);
        }

        [Fact]
        public void A_zoomed_view_scales_turn_and_sideways_lean_but_not_roll_or_forward()
        {
            var s = new PoseShaper { ZoomBase = 60 };
            HeadPose h = Pose();
            s.Shape(ref h, true, false, 30, 0.0, 0);
            h = Pose();
            s.Shape(ref h, true, false, 30, 1.0, 1000);
            float factor = (float)(Math.Tan(15 * Math.PI / 180) / Math.Tan(30 * Math.PI / 180));
            Assert.Equal(0.1f * factor, h.X, 5);
            Assert.Equal(0.05f * factor, h.Y, 5);
            Assert.Equal(0.02f, h.Z);
            Assert.Equal(5f, h.Roll);
            Assert.True(h.Yaw < 20f && h.Yaw > 0f);
        }

        [Fact]
        public void A_view_wider_than_the_base_leaves_the_pose_at_full_scale()
        {
            var s = new PoseShaper { ZoomBase = 60 };
            HeadPose h = Pose();
            s.Shape(ref h, true, false, 90, 0.0, 0);
            h = Pose();
            s.Shape(ref h, true, false, 90, 1.0, 1000);
            Assert.Equal(20f, h.Yaw);
            Assert.Equal(10f, h.Pitch);
            Assert.Equal(0.1f, h.X);
            Assert.Equal(0.05f, h.Y);
        }

        [Fact]
        public void Without_a_base_the_fov_drawn_longest_is_the_reference()
        {
            var s = new PoseShaper();
            HeadPose h = Pose();
            s.Shape(ref h, true, false, 70, 0.0, 0);
            h = Pose();
            s.Shape(ref h, true, false, 70, 60.0, 60000);
            Assert.Equal(20f, h.Yaw);
            h = Pose();
            s.Shape(ref h, true, false, 35, 0.016, 60016);
            Assert.True(h.Yaw < 20f);
        }

        // Two seconds with the sights up, after a second at the hip to ease the pose on.
        private static PoseShaper SightsUp(AimMode mode, out HeadPose h, bool rig = false)
        {
            var s = new PoseShaper { Zoom = false, Aims = true, AimMode = mode, AdsRig = rig };
            h = Pose();
            s.Shape(ref h, true, false, 60, 1.0, 0);
            for (ulong t = 0; t <= 2000; t += 100)
            {
                h = Pose();
                s.Shape(ref h, true, true, 60, 0.1, 1000 + t);
            }
            return s;
        }

        [Fact]
        public void Each_aim_mode_shapes_the_pose_with_the_sights_up()
        {
            PoseShaper s = SightsUp(AimMode.SightsLocked, out HeadPose h);
            Assert.Equal(0f, h.X, 4);
            Assert.Equal(20f, h.Yaw);
            Assert.Equal(0f, s.MarkerOpacity);

            s = SightsUp(AimMode.FreeLookMarker, out h);
            Assert.Equal(0.1f, h.X, 4);
            Assert.Equal(20f, h.Yaw);
            Assert.Equal(1f, s.MarkerOpacity, 3);

            s = SightsUp(AimMode.TrueFreeLook, out h);
            Assert.Equal(0.1f, h.X, 4);
            Assert.Equal(20f, h.Yaw);
            Assert.Equal(0f, s.MarkerOpacity);

            s = SightsUp(AimMode.StockSights, out h);
            Assert.Equal(0f, h.X, 4);
            Assert.Equal(0f, h.Yaw, 4);
            Assert.Equal(5f, h.Roll);
        }

        [Fact]
        public void With_an_ads_rig_sights_locked_leaves_the_lean_for_the_rig_and_stock_sights_still_ease_it()
        {
            SightsUp(AimMode.SightsLocked, out HeadPose h, rig: true);
            Assert.Equal(0.1f, h.X, 4);
            Assert.Equal(20f, h.Yaw);

            SightsUp(AimMode.StockSights, out h, rig: true);
            Assert.Equal(0f, h.X, 4);
            Assert.Equal(0f, h.Yaw, 4);
        }

        [Fact]
        public void Without_ads_the_aim_mode_does_nothing()
        {
            var s = new PoseShaper { Zoom = false, AimMode = AimMode.StockSights };
            HeadPose h = Pose();
            s.Shape(ref h, true, false, 60, 1.0, 0);
            h = Pose();
            s.Shape(ref h, true, true, 60, 2.0, 2000);
            Assert.Equal(20f, h.Yaw);
            Assert.Equal(0.1f, h.X, 4);
        }

        [Fact]
        public void A_mode_changed_with_the_sights_up_rides_the_fade()
        {
            PoseShaper s = SightsUp(AimMode.SightsLocked, out HeadPose h);
            s.AimMode = AimMode.TrueFreeLook;
            h = Pose();
            s.Shape(ref h, true, true, 60, 0.1, 3100);
            Assert.Equal(0f, h.X, 4);
            h = Pose();
            s.Shape(ref h, true, true, 60, 0.05, 3150);
            Assert.True(h.X > 0f && h.X < 0.1f, "lean " + h.X);
        }

        // Nippon Marathon: [first_person] fov = 65 while the race camera eases its own FOV
        // (18 to 20.5 degrees, session s1 of n-swoop). The picture stays at 65, so the head's
        // response must too.
        private static float Drawn(float gameFov, bool firstPerson) => DrawnFieldOfView.Of(gameFov, firstPerson, 65, false, 0f);

        private static bool Shape(PoseShaper s, ref HeadPose h, float gameFov, bool firstPerson, double dt, ulong now)
        {
            s.OwnFov = DrawnFieldOfView.Owned(firstPerson, 65);
            return s.Shape(ref h, true, false, Drawn(gameFov, firstPerson), dt, now);
        }

        [Fact]
        public void First_person_at_a_fixed_fov_keeps_full_response_while_the_game_camera_zooms()
        {
            var s = new PoseShaper();
            HeadPose h = Pose();
            Shape(s, ref h, 20.5f, false, 0.0, 0);
            h = Pose();
            Shape(s, ref h, 20.5f, false, 60.0, 60000);
            ulong now = 60000;
            for (float gameFov = 20.5f; gameFov >= 10f; gameFov -= 0.25f)
            {
                now += 16;
                h = Pose();
                Shape(s, ref h, gameFov, true, 0.016, now);
                Assert.Equal(20f, h.Yaw);
                Assert.Equal(10f, h.Pitch);
                Assert.Equal(0.1f, h.X);
                Assert.Equal(0.05f, h.Y);
            }
        }

        [Fact]
        public void First_person_narrower_than_the_game_camera_is_not_scaled_either()
        {
            var s = new PoseShaper();
            HeadPose h = Pose();
            s.OwnFov = DrawnFieldOfView.Owned(false, 50);
            s.Shape(ref h, true, false, DrawnFieldOfView.Of(90f, false, 50, false, 0f), 0.0, 0);
            h = Pose();
            s.Shape(ref h, true, false, DrawnFieldOfView.Of(90f, false, 50, false, 0f), 60.0, 60000);
            h = Pose();
            s.OwnFov = DrawnFieldOfView.Owned(true, 50);
            s.Shape(ref h, true, false, DrawnFieldOfView.Of(90f, true, 50, false, 0f), 0.016, 60016);
            Assert.Equal(20f, h.Yaw);
            Assert.Equal(0.1f, h.X);
        }

        [Fact]
        public void Time_in_first_person_leaves_the_game_cameras_reference_alone()
        {
            var s = new PoseShaper();
            HeadPose h = Pose();
            Shape(s, ref h, 20f, false, 0.0, 0);
            h = Pose();
            Shape(s, ref h, 20f, false, 30.0, 30000);
            h = Pose();
            Shape(s, ref h, 20f, true, 600.0, 630000);
            h = Pose();
            Shape(s, ref h, 20f, false, 0.016, 630016);
            Assert.Equal(20f, h.Yaw);
            Assert.Equal(0.1f, h.X);
            h = Pose();
            Shape(s, ref h, 10f, false, 0.016, 630032);
            float factor = (float)(Math.Tan(5 * Math.PI / 180) / Math.Tan(10 * Math.PI / 180));
            Assert.Equal(0.1f * factor, h.X, 5);
        }

        [Fact]
        public void Out_of_first_person_the_game_camera_zooming_scales_the_response()
        {
            var s = new PoseShaper();
            HeadPose h = Pose();
            Shape(s, ref h, 20.5f, false, 0.0, 0);
            h = Pose();
            Shape(s, ref h, 20.5f, false, 60.0, 60000);
            h = Pose();
            Shape(s, ref h, 18f, false, 0.016, 60016);
            float factor = (float)(Math.Tan(9 * Math.PI / 180) / Math.Tan(10.25 * Math.PI / 180));
            Assert.Equal(0.1f * factor, h.X, 5);
            Assert.True(h.Yaw < 20f && h.Yaw > 0f, "yaw " + h.Yaw);
        }

        [Fact]
        public void The_drawn_fov_is_the_flown_one_in_the_swoop_then_first_persons_then_the_cameras()
        {
            Assert.Equal(52f, DrawnFieldOfView.Of(40f, true, 65, true, 52f));
            Assert.Equal(52f, DrawnFieldOfView.Of(40f, false, 65, true, 52f));
            Assert.Equal(65f, DrawnFieldOfView.Of(40f, true, 65, false, 0f));
            Assert.Equal(40f, DrawnFieldOfView.Of(40f, true, 0, false, 0f));
            Assert.Equal(40f, DrawnFieldOfView.Of(40f, false, 65, false, 0f));
            Assert.True(DrawnFieldOfView.Owned(true, 65));
            Assert.False(DrawnFieldOfView.Owned(true, 0));
            Assert.False(DrawnFieldOfView.Owned(false, 65));
        }

        [Fact]
        public void The_swoop_eases_the_response_with_its_fov_and_leaves_the_reference_alone()
        {
            var s = new PoseShaper();
            HeadPose h = Pose();
            Shape(s, ref h, 20.5f, false, 0.0, 0);
            h = Pose();
            Shape(s, ref h, 20.5f, false, 60.0, 60000);
            h = Pose();
            Shape(s, ref h, 18f, false, 0.016, 60016);
            float game = h.X;
            Assert.True(game < 0.1f);

            s.Flown = true;
            h = Pose();
            s.Shape(ref h, true, false, DrawnFieldOfView.Of(18f, false, 65, true, 18f), 0.016, 60032);
            Assert.Equal(game, h.X, 5);
            h = Pose();
            s.Shape(ref h, true, false, DrawnFieldOfView.Of(18f, false, 65, true, 19.5f), 0.016, 60048);
            Assert.True(h.X > game && h.X < 0.1f, "lean " + h.X);
            h = Pose();
            s.Shape(ref h, true, false, DrawnFieldOfView.Of(18f, false, 65, true, 65f), 600.0, 660048);
            Assert.Equal(0.1f, h.X);

            s.Flown = false;
            h = Pose();
            Shape(s, ref h, 18f, false, 0.016, 660064);
            Assert.Equal(game, h.X, 5);
        }

        [Fact]
        public void A_swoop_to_a_first_person_fov_narrower_than_the_reference_lands_without_a_jump()
        {
            var s = new PoseShaper { ZoomBase = 75 };
            HeadPose h = Pose();
            s.Shape(ref h, true, false, 75f, 0.0, 0);
            h = Pose();
            s.Shape(ref h, true, false, 75f, 0.5, 500);
            Assert.Equal(20f, h.Yaw);

            // Leaving the game camera, the flight scales as the game camera does at that FOV.
            s.Flown = true;
            s.FlownShare = 0;
            h = Pose();
            s.Shape(ref h, true, false, 65f, 0.016, 516);
            Assert.True(h.Yaw < 19f, "yaw " + h.Yaw);
            // Landing at the eye, it is first person's full scale, as the next frame is.
            s.FlownShare = 1;
            h = Pose();
            s.Shape(ref h, true, false, 65f, 0.016, 532);
            float landing = h.Yaw;
            s.Flown = false;
            s.OwnFov = true;
            h = Pose();
            s.Shape(ref h, true, false, 65f, 0.016, 548);
            Assert.Equal(h.Yaw, landing, 4);
        }
    }
}
