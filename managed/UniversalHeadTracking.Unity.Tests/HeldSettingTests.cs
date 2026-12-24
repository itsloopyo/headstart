// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class HeldSettingTests
    {
        private const int Ours = 32749;
        private int _value = 60;
        private readonly HeldSetting _held;

        public HeldSettingTests()
        {
            _held = new HeldSetting(Ours, () => _value, v => _value = v);
        }

        [Fact]
        public void The_games_own_value_is_back_after_and_is_given_back_once()
        {
            _held.Hold();
            Assert.Equal(Ours, _value);
            _held.GiveBack();
            Assert.Equal(60, _value);
            _value = Ours;
            _held.GiveBack();
            Assert.Equal(Ours, _value);
        }

        [Fact]
        public void What_the_player_chose_meanwhile_stays()
        {
            _held.Hold();
            _value = 30;
            _held.GiveBack();
            Assert.Equal(30, _value);
            _held.Hold();
            _held.GiveBack();
            Assert.Equal(30, _value);
        }

        [Fact]
        public void A_frame_that_never_gave_it_back_does_not_make_ours_the_games_own()
        {
            _held.Hold();
            _held.Hold();
            _held.GiveBack();
            Assert.Equal(60, _value);
        }
    }
}
