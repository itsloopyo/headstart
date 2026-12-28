// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Linq;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class CentredLensesTests
    {
        private class Camera { }

        private class Fog
        {
            private void OnRenderImage(int from, int to) { }

            public void UpdateShaderParameters(Camera camera) { }

            private void PrepareFogParameters(Camera cam) { }

            public void Other() { }
        }

        [Theory]
        [InlineData("TheForestAtmosphere", "UpdateShaderParameters")]
        [InlineData("PlanetaryFogImageEffect", "OnRenderImage")]
        [InlineData("TacFogPostEffect", "OnRenderImage")]
        [InlineData("vgStylisticFog", "PrepareFogParameters")]
        [InlineData("vgDeferredGlobalFog", "PrepareFogParameters")]
        public void A_games_fog_is_reached_where_it_works_out_the_corners(string fog, string method)
        {
            Assert.Equal(new[] { method }, CentredLenses.In(name => name == fog ? typeof(Fog) : null).Select(m => m.Name));
        }

        [Fact]
        public void A_game_without_such_a_fog_has_nothing_to_reach()
        {
            Assert.Empty(CentredLenses.In(name => null));
            Assert.Empty(CentredLenses.In(name => typeof(string)));
        }

        // What the games do: a corner's direction, made as long as reaches the far plane there.
        [Fact]
        public void The_corners_of_a_centred_lens_are_the_games_own()
        {
            const double tan = 0.7, aspect = 1.6;
            var games = new List<double[]> { new[] { -tan * aspect, tan }, new[] { tan * aspect, tan }, new[] { tan * aspect, -tan }, new[] { -tan * aspect, -tan } };
            for (int i = 0; i < 4; i++)
            {
                CentredLenses.Corner(i, (float)(1 / (tan * aspect)), 0f, (float)(1 / tan), 0f, out float right, out float up);
                Assert.Equal(games[i][0], right, 5);
                Assert.Equal(games[i][1], up, 5);
            }
        }

        // A headset's left eye: 0.95 radians to the left, 0.7 to the right, 0.8 up and 0.85 down.
        [Fact]
        public void The_corners_of_an_eye_are_where_its_lens_ends()
        {
            double left = -Math.Tan(0.95), right = Math.Tan(0.7), top = Math.Tan(0.8), bottom = -Math.Tan(0.85);
            float m00 = (float)(2 / (right - left)), m02 = (float)((right + left) / (right - left));
            float m11 = (float)(2 / (top - bottom)), m12 = (float)((top + bottom) / (top - bottom));
            var ends = new[] { new[] { left, top }, new[] { right, top }, new[] { right, bottom }, new[] { left, bottom } };
            for (int i = 0; i < 4; i++)
            {
                CentredLenses.Corner(i, m00, m02, m11, m12, out float x, out float y);
                Assert.Equal(ends[i][0], x, 4);
                Assert.Equal(ends[i][1], y, 4);
            }
        }
    }
}
