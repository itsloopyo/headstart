// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using CameraUnlock.Core.Config;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class SettingsRowNameTests
    {
        // Settings logs a profile's default for a row under the row's key in the file.
        [Fact]
        public void The_rows_a_profile_can_default_are_keyed_as_the_log_names_them()
        {
            Assert.Equal("ToggleKey", ConfigConcepts.ToggleKey.Key);
            Assert.Equal("CycleTrackingModeKey", ConfigConcepts.CycleTrackingModeKey.Key);
            Assert.Equal("YawModeKey", ConfigConcepts.YawModeKey.Key);
            Assert.Equal("FirstPersonKey", ConfigConcepts.FirstPersonKey.Key);
            Assert.Equal("LightMultiplier", ConfigConcepts.LightMultiplier.Key);
            Assert.Equal("PositionLimitX", ConfigConcepts.PositionLimitX.Key);
            Assert.Equal("PositionLimitY", ConfigConcepts.PositionLimitY.Key);
            Assert.Equal("PositionLimitYDown", ConfigConcepts.PositionLimitYDown.Key);
            Assert.Equal("PositionLimitZ", ConfigConcepts.PositionLimitZ.Key);
            Assert.Equal("PositionLimitZBack", ConfigConcepts.PositionLimitZBack.Key);
        }
    }
}
