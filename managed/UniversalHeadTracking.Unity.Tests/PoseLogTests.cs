// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using UniversalHeadTracking.Unity.Pose;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    // The test runner is not a dev build, so these are release's lines.
    public class PoseLogTests
    {
        private static HeadPose Yaw(float yaw) => new HeadPose { Yaw = yaw };

        [Fact]
        public void A_head_held_still_is_logged_once_it_has_settled()
        {
            PoseLog log = new PoseLog();
            Assert.False(log.ShouldLog(Yaw(0), 0f));
            Assert.False(log.ShouldLog(Yaw(0), 0.4f));
            Assert.True(log.ShouldLog(Yaw(0), 0.5f));
            Assert.False(log.ShouldLog(Yaw(0), 300f));
        }

        [Fact]
        public void A_head_that_keeps_moving_is_not_logged_until_it_stops()
        {
            PoseLog log = new PoseLog();
            log.ShouldLog(Yaw(0), 0f);
            Assert.True(log.ShouldLog(Yaw(0), 1f));
            for (int i = 1; i <= 700; i++) Assert.False(log.ShouldLog(Yaw(i % 2 == 0 ? 20 : -20), 1f + i * 0.1f));
            Assert.False(log.ShouldLog(Yaw(-20), 71.4f));
            Assert.False(log.ShouldLog(Yaw(-20), 71.8f));
            Assert.True(log.ShouldLog(Yaw(-20), 71.9f));
        }

        [Fact]
        public void A_settled_head_is_logged_at_most_once_a_minute()
        {
            PoseLog log = new PoseLog();
            log.ShouldLog(Yaw(0), 0f);
            Assert.True(log.ShouldLog(Yaw(0), 1f));
            Assert.False(log.ShouldLog(Yaw(10), 2f));
            Assert.False(log.ShouldLog(Yaw(10), 30f));
            Assert.False(log.ShouldLog(Yaw(-10), 50f));
            Assert.False(log.ShouldLog(Yaw(-10), 60.9f));
            Assert.True(log.ShouldLog(Yaw(-10), 1f + PoseLog.ReleaseGapSeconds));
        }

        [Fact]
        public void A_lean_counts_as_a_move()
        {
            PoseLog log = new PoseLog();
            log.ShouldLog(Yaw(0), 0f);
            Assert.True(log.ShouldLog(Yaw(0), 1f));
            HeadPose leaned = new HeadPose { X = PoseLog.Metres * 2 };
            Assert.False(log.ShouldLog(leaned, 70f));
            Assert.True(log.ShouldLog(leaned, 70.5f));
            Assert.False(log.ShouldLog(new HeadPose { Yaw = PoseLog.Degrees, X = PoseLog.Metres * 2 }, 200f));
        }
    }
}
