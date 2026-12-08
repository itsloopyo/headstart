// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using UniversalHeadTracking.Unity.Profiles;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class OnlineProfileTests
    {
        private static Profile Parse(string online) => Profile.Parse("schema = 1\n[online]\n" + online, "online.toml");

        [Fact]
        public void The_path_splits_into_the_holder_and_the_member_written()
        {
            OnlineSection o = Parse(@"
path = ""Player.m_localPlayer.m_animEvent.m_lookAt""
value = ""look_target""
from = ""Player.m_localPlayer.m_eye""
distance_m = 50
rate_hz = 10
").Online;
            Assert.Equal("Player.m_localPlayer.m_animEvent", o.Owner.ToString());
            Assert.Equal("m_lookAt", o.Member);
            Assert.Equal(OnlineValue.LookTarget, o.Value);
            Assert.Equal("Player.m_localPlayer.m_eye", o.From.ToString());
            Assert.Equal(50, o.DistanceM);
            Assert.Equal(10, o.RateHz);
        }

        [Fact]
        public void Distance_and_rate_default_and_from_is_optional()
        {
            OnlineSection o = Parse("path = \"$camera_root.look\"\nvalue = \"look_target\"").Online;
            Assert.Equal("$camera_root", o.Owner.ToString());
            Assert.Null(o.From);
            Assert.Equal(100, o.DistanceM);
            Assert.Equal(20, o.RateHz);
        }

        [Fact]
        public void A_profile_without_the_section_sends_nothing()
        {
            Assert.Null(Profile.Parse("schema = 1", "none.toml").Online);
        }

        [Theory]
        [InlineData("value = \"look_target\"", "path must end in the member")]
        [InlineData("path = \"m_lookAt\"\nvalue = \"look_target\"", "path must end in the member")]
        [InlineData("path = \"Player.Get()\"\nvalue = \"look_target\"", "path must end in the member")]
        [InlineData("path = \"Player.Local.look\"", "value must be look_target")]
        [InlineData("path = \"Player.Local.look\"\nvalue = \"look_dir\"", "value must be look_target, not look_dir")]
        [InlineData("path = \"Player.Local.look\"\nvalue = \"look_target\"\nrate_hz = 60", "rate_hz must be above 0 and at most 30")]
        [InlineData("path = \"Player.Local.look\"\nvalue = \"look_target\"\nrate_hz = 0", "rate_hz must be above 0")]
        [InlineData("path = \"Player.Local.look\"\nvalue = \"look_target\"\ndistance_m = 0", "distance_m must be above 0")]
        [InlineData("path = \"Player.Local.look\"\nvalue = \"look_target\"\nspeed = 1", "[online] has an unknown key 'speed'")]
        public void A_bad_section_throws_with_the_file_and_the_reason(string online, string message)
        {
            ProfileException e = Assert.Throws<ProfileException>(() => Parse(online));
            Assert.Contains("online.toml", e.Message);
            Assert.Contains(message, e.Message);
        }
    }
}
