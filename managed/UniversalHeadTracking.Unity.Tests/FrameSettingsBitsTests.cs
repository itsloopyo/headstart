// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class FrameSettingsBitsTests
    {
        private static FrameSettingsBits Of(params int[] bits)
        {
            var b = new FrameSettingsBits();
            foreach (int bit in bits) b.Set(bit);
            return b;
        }

        [Fact]
        public void A_bit_of_either_half_is_where_hdrp_has_it()
        {
            FrameSettingsBits b = Of(0, 63, 64, 82);
            Assert.Equal(1ul | 1ul << 63, b.Low);
            Assert.Equal(1ul | 1ul << 18, b.High);
        }

        [Fact]
        public void The_games_own_overrides_stay_beside_ours()
        {
            FrameSettingsBits mask = Of(5, 81), bits = Of(5, 81);
            FrameSettingsBits.WithOurs(true, Of(29, 78, 81), Of(78), ref mask, ref bits);
            Assert.Equal(Of(5, 29, 78, 81), mask);
            Assert.Equal(Of(5, 78), bits);
        }

        [Fact]
        public void The_mask_of_a_camera_that_is_not_custom_says_nothing()
        {
            FrameSettingsBits mask = Of(5, 81), bits = Of(5, 81);
            FrameSettingsBits.WithOurs(false, Of(29, 81), Of(), ref mask, ref bits);
            Assert.Equal(Of(29, 81), mask);
            Assert.Equal(Of(5), bits);
        }
    }
}
