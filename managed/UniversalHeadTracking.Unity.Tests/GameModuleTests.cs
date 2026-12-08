// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using CameraUnlock.Core.Data;
using UniversalHeadTracking.Unity.Runtime.Modules;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class AdsRigSplitTests
    {
        // Past AdsFade's lower and raise times.
        private const ulong Settled = 1000;
        private static readonly Vec3 Forward = new Vec3(0f, 0f, 1f);
        // Right, up and leaning in, in the backend's axes (z forward).
        private static readonly Vec3 Lean = new Vec3(0.2f, 0.05f, 0.3f);

        private static AdsRigSplit Settle(bool handOver, bool sights, float stop = float.PositiveInfinity, bool rig = true, Vec3? lean = null)
        {
            var s = new AdsRigSplit();
            s.Update(lean ?? Lean, Forward, handOver, sights, stop, rig, 0);
            s.Update(lean ?? Lean, Forward, handOver, sights, stop, rig, Settled);
            return s;
        }

        private static void Near(Vec3 expected, Vec3 actual)
        {
            Assert.Equal(expected.X, actual.X, 4);
            Assert.Equal(expected.Y, actual.Y, 4);
            Assert.Equal(expected.Z, actual.Z, 4);
        }

        [Fact]
        public void At_the_hip_the_view_carries_the_whole_lean_and_the_dot_shows()
        {
            AdsRigSplit s = Settle(handOver: false, sights: false);
            Near(Lean, s.Camera);
            Near(Vec3.Zero, s.Rig);
            Assert.Equal(1f, s.DotOpacity, 4);
        }

        [Fact]
        public void Sights_up_hand_the_lean_across_the_aim_to_the_rig_and_hide_the_dot()
        {
            AdsRigSplit s = Settle(handOver: true, sights: true);
            Near(new Vec3(0f, 0f, 0.3f), s.Camera);
            Near(new Vec3(0.2f, 0.05f, 0f), s.Rig);
            Assert.Equal(0f, s.DotOpacity, 4);
        }

        [Fact]
        public void A_drawn_bow_hands_the_lean_over_and_keeps_the_dot()
        {
            AdsRigSplit s = Settle(handOver: true, sights: false);
            Near(new Vec3(0.2f, 0.05f, 0f), s.Rig);
            Assert.Equal(1f, s.DotOpacity, 4);
        }

        [Fact]
        public void Sights_up_in_free_look_keep_the_lean_on_the_view_and_hide_the_dot()
        {
            AdsRigSplit s = Settle(handOver: false, sights: true);
            Near(Lean, s.Camera);
            Near(Vec3.Zero, s.Rig);
            Assert.Equal(0f, s.DotOpacity, 4);
        }

        [Fact]
        public void The_forward_stop_holds_the_eye_short_of_the_weapon()
        {
            AdsRigSplit s = Settle(handOver: true, sights: true, stop: 0.1f);
            Near(new Vec3(0f, 0f, 0.1f), s.Camera);
        }

        [Fact]
        public void With_no_rig_the_lean_across_the_aim_eases_out_instead()
        {
            AdsRigSplit s = Settle(handOver: true, sights: true, rig: false);
            Near(new Vec3(0f, 0f, 0.3f), s.Camera);
            Near(Vec3.Zero, s.Rig);
        }

        [Theory]
        [InlineData(0u)]
        [InlineData(40u)]
        [InlineData(120u)]
        public void The_two_shares_sum_to_the_lean_on_the_way_up(uint ms)
        {
            var s = new AdsRigSplit();
            s.Update(Lean, Forward, false, false, float.PositiveInfinity, true, 0);
            s.Update(Lean, Forward, true, true, float.PositiveInfinity, true, 10);
            s.Update(Lean, Forward, true, true, float.PositiveInfinity, true, 10 + ms);
            Near(Lean, s.Camera + s.Rig);
        }

        [Fact]
        public void Stop_starts_the_next_aim_from_the_hip()
        {
            AdsRigSplit s = Settle(handOver: true, sights: true);
            s.Stop();
            Near(Vec3.Zero, s.Camera);
            Near(Vec3.Zero, s.Rig);
            Assert.Equal(1f, s.DotOpacity);
            s.Update(Lean, Forward, false, false, float.PositiveInfinity, true, 2000);
            Near(Lean, s.Camera);
        }
    }

    public class GooseControlsTests
    {
        [Fact]
        public void The_goose_walks_slower_the_further_from_straight_ahead_it_is_pushed()
        {
            Assert.Equal(1f, GooseControls.SpeedShare(1f));
            Assert.Equal(GooseControls.SidewaysSpeedShare, GooseControls.SpeedShare(0f));
            Assert.Equal(GooseControls.BackwardSpeedShare, GooseControls.SpeedShare(-1f));
            Assert.Equal((1f + GooseControls.SidewaysSpeedShare) / 2f, GooseControls.SpeedShare(0.5f), 4);
            Assert.Equal((GooseControls.SidewaysSpeedShare + GooseControls.BackwardSpeedShare) / 2f, GooseControls.SpeedShare(-0.5f), 4);
            // A cosine a rounding error past the ends.
            Assert.Equal(1f, GooseControls.SpeedShare(1.0001f));
            Assert.Equal(GooseControls.BackwardSpeedShare, GooseControls.SpeedShare(-1.0001f));
        }

        [Fact]
        public void The_look_stick_is_still_inside_its_dead_zone_and_full_at_full_tilt()
        {
            Assert.Equal(0f, GooseControls.Stick(GooseControls.StickDeadZone));
            Assert.Equal(0f, GooseControls.Stick(-0.1f));
            Assert.Equal(1f, GooseControls.Stick(1f));
            Assert.Equal(-1f, GooseControls.Stick(-1.2f));
            Assert.Equal(0.5f, GooseControls.Stick(GooseControls.StickDeadZone + (1f - GooseControls.StickDeadZone) / 2f), 4);
        }

        [Fact]
        public void The_body_turns_to_the_view_the_short_way_round_no_faster_than_its_rate()
        {
            Assert.Equal(10f, GooseControls.BodyYaw(10f, 10f, 0.02f), 4);
            Assert.Equal(12f, GooseControls.BodyYaw(10f, 12f, 0.02f), 4);
            Assert.Equal(350f + GooseControls.BodyDegreesPerSecond * 0.02f, GooseControls.BodyYaw(350f, 80f, 0.02f), 3);
            Assert.Equal(10f - GooseControls.BodyDegreesPerSecond * 0.02f, GooseControls.BodyYaw(10f, 280f, 0.02f), 3);
            Assert.Equal(362f, GooseControls.BodyYaw(358f, 2f, 0.02f), 3);
        }
    }
}
