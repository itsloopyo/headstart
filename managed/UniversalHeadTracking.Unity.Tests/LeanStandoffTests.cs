// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using UniversalHeadTracking.Unity.Pose;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class LeanStandoffTests
    {
        // Gone Home on the owner's desktop: GameFov 75 vertical on 5120x1440.
        private static readonly float TanV = (float)Math.Tan(75.0 / 2 * Math.PI / 180);
        private static readonly float CornerPerNear = LeanStandoff.CornerPerNear(TanV * 5120f / 1440f, TanV);

        [Fact]
        public void A_wide_picture_at_unitys_default_near_clip_no_longer_holds_the_eye_a_metre_off_walls()
        {
            // What the backend used to hold the eye off at: Unity's default 0.3 m near clip's corner.
            Assert.True(LeanStandoff.Reach(0.3f, CornerPerNear) > 1f);
            Assert.Equal(0.15f, LeanStandoff.Standoff(0.15f, 0f, CornerPerNear), 5);
        }

        [Fact]
        public void The_fitted_near_clip_keeps_every_corner_inside_the_standoff()
        {
            float near = LeanStandoff.FitNear(0.15f, CornerPerNear);
            Assert.Equal(0.15f, LeanStandoff.Reach(near, CornerPerNear), 5);
            Assert.True(near > 0f && near < 0.3f);
        }

        [Fact]
        public void A_near_clip_that_cannot_come_in_sets_the_standoff()
        {
            // First person's own near clip or a profile's min_near_clip_m.
            float floor = 0.15f;
            float standoff = LeanStandoff.Standoff(0.10f, floor, CornerPerNear);
            Assert.Equal(LeanStandoff.Reach(floor, CornerPerNear), standoff, 5);
            Assert.Equal(floor, LeanStandoff.FitNear(standoff, CornerPerNear), 5);
        }

        [Fact]
        public void An_orthographic_corner_is_the_near_clip_itself()
        {
            Assert.Equal(1f, LeanStandoff.CornerPerNear(0f, 0f), 6);
        }
    }
}
