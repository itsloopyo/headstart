// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using UniversalHeadTracking.Unity.Pose;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class FovOverrideTests
    {
        private const double HalfDegToRad = Math.PI / 360.0;

        [Fact]
        public void The_games_own_FOV_is_drawn_while_GameFov_is_0()
        {
            var o = new FovOverride("the view", null);
            Assert.Equal(70.0, o.Draw(70, 0, false, 0.1));
        }

        [Fact]
        public void The_unzoomed_FOV_is_drawn_at_GameFov_and_a_scope_keeps_its_ratio()
        {
            var o = new FovOverride("the view", null);
            for (int i = 0; i < 100; i++) o.Draw(70, 90, false, 0.1);
            for (int i = 0; i < 300; i++) o.Draw(30, 90, true, 0.1);
            Assert.Equal(70.0, o.LastBase, 3);
            Assert.Equal(90.0, o.Draw(70, 90, false, 0.1), 3);
            double sights = o.Draw(30, 90, true, 0.1);
            Assert.Equal(Math.Tan(15 * 2 * HalfDegToRad) / Math.Tan(35 * 2 * HalfDegToRad),
                         Math.Tan(sights * HalfDegToRad) / Math.Tan(45 * 2 * HalfDegToRad), 6);
        }

        [Fact]
        public void The_games_setting_is_the_base_where_it_reads()
        {
            var o = new FovOverride("the view", null) { Base = 80 };
            Assert.Equal(90.0, o.Draw(80, 90, false, 0.1), 3);
        }

        [Fact]
        public void Rescale_leaves_a_value_that_is_no_angle_and_stays_under_179()
        {
            Assert.Equal(70.0, FovOverride.Rescale(70, 0, 90));
            Assert.Equal(70.0, FovOverride.Rescale(70, 70, 0));
            Assert.Equal(179.0, FovOverride.Rescale(178, 60, 140));
        }

        [Fact]
        public void First_persons_own_FOV_is_kept_out_of_the_reference_and_a_swoop_to_it_stays_at_GameFov()
        {
            var o = new FovOverride("the view", null);
            for (int i = 0; i < 100; i++) o.Draw(60, 90, false, 0.1);
            double a = Math.Tan(60 * HalfDegToRad), b = Math.Tan(90 * HalfDegToRad);
            foreach (double share in new[] { 0.0, 0.01, 0.25, 0.5, 0.99, 1.0 })
            {
                o.SetOwn(90, share);
                double flown = Math.Atan(a + share * (b - a)) / HalfDegToRad;
                Assert.Equal(90.0, o.Draw(flown, 90, false, 0.016), 3);
            }
            for (int i = 0; i < 600; i++) o.Draw(90, 90, false, 0.1);
            o.SetOwn(0, 0);
            Assert.Equal(90.0, o.Draw(60, 90, false, 0.1), 3);
            Assert.Equal(60.0, o.LastBase, 3);
        }

        [Fact]
        public void A_profile_that_keeps_the_games_FOV_draws_it_at_any_GameFov_and_still_learns_the_base()
        {
            var o = new FovOverride("the view", "the FOV is set shot by shot");
            for (int i = 0; i < 100; i++) Assert.Equal(18.0, o.Draw(18, 65, false, 0.1));
            Assert.Equal(9.0, o.Draw(9, 65, true, 0.1));
            Assert.Equal(18.0, o.LastBase, 3);
            o.SetOwn(90, 1);
            Assert.Equal(90.0, o.Draw(90, 65, false, 0.1));
        }

        [Fact]
        public void A_first_frame_takes_its_own_FOV_as_the_base()
        {
            var o = new FovOverride("the view", null);
            Assert.Equal(85.0, o.Draw(60, 85, false, 0.0), 3);
        }
    }
}
