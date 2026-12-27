// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class CarriedHoldTests
    {
        [Fact]
        public void A_view_that_was_never_carried_is_not_held() => Assert.False(new CarriedHold(1f).Holds(false, 0f));

        [Fact]
        public void The_view_is_held_for_a_second_once_the_game_lets_go()
        {
            var hold = new CarriedHold(1f);
            Assert.True(hold.Holds(true, 10f));
            Assert.True(hold.Holds(true, 50f));
            Assert.True(hold.Holds(false, 50.02f));
            Assert.True(hold.Holds(false, 50.9f));
            Assert.False(hold.Holds(false, 51f));
            Assert.False(hold.Holds(false, 60f));
        }

        [Fact]
        public void Paused_time_does_not_count()
        {
            var hold = new CarriedHold(1f);
            hold.Holds(true, 10f);
            for (int frame = 0; frame < 1000; frame++) Assert.True(hold.Holds(false, 10.5f));
            Assert.False(hold.Holds(false, 11.1f));
        }

        [Fact]
        public void Carried_again_while_held_starts_the_second_anew()
        {
            var hold = new CarriedHold(1f);
            hold.Holds(true, 10f);
            hold.Holds(false, 10.8f);
            Assert.True(hold.Holds(true, 10.9f));
            Assert.True(hold.Holds(false, 11.8f));
            Assert.False(hold.Holds(false, 12f));
        }

        // Below Zero's MainCameraControl turns the camera back by 5 * deltaTime of what is left each frame. The view follows it
        // while held, and after that leaves the aim up to 42 degrees of room.
        [Theory]
        [InlineData(1f, 0f, 1f)]
        [InlineData(0f, 41f, 43f)]
        public void A_camera_that_eases_back_after_a_dismount_leaves_the_body_ahead(float seconds, float least, float most)
        {
            var hold = new CarriedHold(seconds);
            float camera = 60f, view = 60f, time = 5f;
            hold.Holds(true, time);
            for (int frame = 0; frame < 90 * 4; frame++)
            {
                time += 1f / 90f;
                camera -= camera * 5f / 90f;
                if (hold.Holds(false, time)) view = camera;
                else if (view - camera > 42f) view = camera + 42f;
            }
            Assert.InRange(view - camera, least, most);
        }
    }
}
