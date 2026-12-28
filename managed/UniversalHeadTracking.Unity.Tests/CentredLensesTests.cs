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

            private void UpdateShaderProperties() { }

            private void UpdateMaterialProperties() { }

            private void UpdateMaterialPropertiesRG(int cameraData) { }

            private static void UpdateGlobalShaderConstants(Camera camera) { }

            public void Other() { }
        }

        [Theory]
        [InlineData("TheForestAtmosphere", "UpdateShaderParameters")]
        [InlineData("PlanetaryFogImageEffect", "OnRenderImage")]
        [InlineData("TacFogPostEffect", "OnRenderImage")]
        [InlineData("vgStylisticFog", "PrepareFogParameters")]
        [InlineData("vgDeferredGlobalFog", "PrepareFogParameters")]
        [InlineData("HBAO", "UpdateShaderProperties")]
        [InlineData("HorizonBasedAmbientOcclusion.Universal.HBAORendererFeature.HBAORenderPass", "UpdateMaterialProperties")]
        [InlineData("HorizonBasedAmbientOcclusion.Universal.HBAORendererFeature.HBAORenderPass", "UpdateMaterialPropertiesRG")]
        [InlineData("AmplifyOcclusionBase", "UpdateGlobalShaderConstants")]
        [InlineData("AmplifyOcclusion.AmplifyOcclusionCommon", "UpdateGlobalShaderConstants")]
        public void An_effect_is_reached_where_it_works_out_what_the_camera_sees(string fog, string method)
        {
            Assert.Contains(method, CentredLenses.In(name => name == fog ? typeof(Fog) : null).Select(m => m.Name));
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

        // The effects' own, from a field of view and a shape: some with up and down the other way round.
        [Theory]
        [InlineData(1f)]
        [InlineData(-1f)]
        public void The_view_of_a_centred_lens_is_the_effects_own(float up)
        {
            const float tan = 0.7f, across = 1.12f;
            float x = 2f * across, y = up * 2f * tan, z = -across, w = up * -tan;
            CentredLenses.View(ref x, ref y, ref z, ref w, 1f / across, 0f, 1f / tan, 0f);
            Assert.Equal(new[] { 2f * across, up * 2f * tan, -across, up * -tan }, new[] { x, y, z, w });
        }

        [Theory]
        [InlineData(1f)]
        [InlineData(-1f)]
        public void The_view_of_an_eye_begins_and_ends_where_its_lens_does(float up)
        {
            const float left = -1.4f, right = 0.84f, top = 1.03f, bottom = -1.14f;
            float x = 1f, y = up, z = 0f, w = 0f;
            CentredLenses.View(ref x, ref y, ref z, ref w, 2f / (right - left), (right + left) / (right - left), 2f / (top - bottom), (top + bottom) / (top - bottom));
            Assert.Equal(left, z, 4);
            Assert.Equal(right, x + z, 4);
            Assert.Equal(up * bottom, w, 4);
            Assert.Equal(up * top, y + w, 4);
        }
    }
}
