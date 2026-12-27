// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class VolumetricLightsTests
    {
        private struct Matrix4x4 { }

        private class VolumetricLightRenderer { }

        private class Lamp
        {
            private void VolumetricLightRenderer_PreRenderEvent(VolumetricLightRenderer renderer, Matrix4x4 viewProj) { }
        }

        private class OfAnotherKind
        {
            private void VolumetricLightRenderer_PreRenderEvent(VolumetricLightRenderer renderer) { }
        }

        private static string Found(Type lamp) => VolumetricLights.In(name => name == "VolumetricLight" ? lamp : null)?.DeclaringType.Name;

        [Fact]
        public void A_lamp_is_reached_where_it_is_handed_the_matrix_its_haze_is_drawn_by()
        {
            Assert.Equal("Lamp", Found(typeof(Lamp)));
            Assert.Null(Found(typeof(OfAnotherKind)));
            Assert.Null(Found(typeof(string)));
            Assert.Null(Found(null));
        }

        [Fact]
        public void The_haze_keeps_its_own_clip_distances_in_the_eyes_lens()
        {
            const float far = 500f;
            VolumetricLights.DepthOf(VolumetricLights.Near, far, out float m22, out float m23);
            // Clip z over w for something `d` ahead, which is at z = -d.
            float At(float d) => (m22 * -d + m23) / d;
            Assert.Equal(-1f, At(VolumetricLights.Near), 3);
            Assert.Equal(1f, At(far), 3);
        }
    }
}
