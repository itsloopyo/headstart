// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class GlassTests
    {
        [Theory]
        [InlineData(false, false, false, true, 0f, true)]    // the world
        [InlineData(false, false, true, false, -5f, true)]   // the sky behind it
        [InlineData(false, false, false, false, -5f, false)] // a view of somewhere else
        [InlineData(false, false, true, false, 3f, false)]   // what is laid over the picture
        [InlineData(false, false, true, false, 0f, false)]   // the same depth: it may come after the world
        [InlineData(false, true, true, false, -5f, false)]   // the gun in the player's hands
        [InlineData(true, false, true, false, -5f, false)]   // a flat picture
        public void Only_the_world_and_what_lies_behind_it_is_seen_in_the_glass(bool orthographic, bool held, bool headed, bool first, float depth, bool draws)
        {
            Assert.Equal(draws, GlassCameras.Draws(orthographic, held, headed, first, depth, 0f));
            Assert.Equal(draws, GlassCameras.Draws(orthographic, held, headed, first, depth + 10f, 10f));
        }
    }
}
