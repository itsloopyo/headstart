// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using CameraUnlock.Core.Config;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class HotkeysCharacterizationTests
    {
        private static readonly string Toggle = ConfigConcepts.ToggleKey.CanonicalDefault;
        private static readonly string Cycle = ConfigConcepts.CycleTrackingModeKey.CanonicalDefault;
        private static readonly string Yaw = ConfigConcepts.YawModeKey.CanonicalDefault;
        private static readonly string Aim = ConfigConcepts.TrueFreeLookKey.CanonicalDefault;
        private static readonly string First = ConfigConcepts.FirstPersonKey.CanonicalDefault;

        [Fact]
        public void The_summary_lists_the_keys_the_game_has()
        {
            string three = "toggle [" + Toggle + "], cycle tracking mode [" + Cycle + "], yaw mode [" + Yaw + "]";
            Assert.Equal(three, new Hotkeys(Toggle, Cycle, Yaw, null, null).Summary);
            Assert.Equal(three + ", aim mode [" + Aim + "]", new Hotkeys(Toggle, Cycle, Yaw, Aim, null).Summary);
            Assert.Equal(three + ", first person [" + First + "]", new Hotkeys(Toggle, Cycle, Yaw, null, First).Summary);
            Assert.Equal(three + ", aim mode [" + Aim + "], first person [" + First + "]", new Hotkeys(Toggle, Cycle, Yaw, Aim, First).Summary);
        }

        [Theory]
        [InlineData(0, "ToggleKey")]
        [InlineData(1, "CycleTrackingModeKey")]
        [InlineData(2, "YawModeKey")]
        [InlineData(3, "TrueFreeLookKey")]
        [InlineData(4, "FirstPersonKey")]
        public void A_key_that_is_no_key_names_its_row(int which, string row)
        {
            var keys = new[] { Toggle, Cycle, Yaw, Aim, First };
            keys[which] = "NoSuchKey";
            InvalidOperationException e = Assert.Throws<InvalidOperationException>(() => new Hotkeys(keys[0], keys[1], keys[2], keys[3], keys[4]));
            Assert.StartsWith("[Hotkeys] " + row + "=NoSuchKey: ", e.Message);
        }

        // The test runner is never the window in front, so no key counts.
        [Fact]
        public void Nothing_fires_while_another_window_has_focus()
        {
            var keys = new Hotkeys(Toggle, Cycle, Yaw, Aim, First);
            keys.SkipHeld();
            keys.Poll();
            Assert.False(keys.Toggle || keys.CycleTrackingMode || keys.YawMode || keys.AimMode || keys.FirstPerson);
        }
    }
}
