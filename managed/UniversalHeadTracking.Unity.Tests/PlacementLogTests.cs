// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class PlacementLogTests
    {
        [Fact]
        public void The_first_place_is_logged_even_at_the_game_s_own()
        {
            Assert.True(new PlacementLog().ShouldLog(0f, 0f, 0f));
        }

        [Fact]
        public void A_new_place_is_logged_at_most_once_a_second()
        {
            PlacementLog log = new PlacementLog();
            Assert.True(log.ShouldLog(0f, 0f, 10f));
            Assert.False(log.ShouldLog(-300f, 0f, 10.5f));
            Assert.True(log.ShouldLog(-300f, 0f, 11f));
            Assert.False(log.ShouldLog(300f, 0f, 11.9f));
        }

        [Fact]
        public void A_place_within_a_few_units_of_the_one_logged_is_not_logged_again()
        {
            PlacementLog log = new PlacementLog();
            Assert.True(log.ShouldLog(-300f, 20f, 0f));
            Assert.False(log.ShouldLog(-300f + PlacementLog.MinMove, 20f - PlacementLog.MinMove, 5f));
            Assert.True(log.ShouldLog(-300f, 20f + PlacementLog.MinMove + 0.5f, 6f));
        }
    }
}
