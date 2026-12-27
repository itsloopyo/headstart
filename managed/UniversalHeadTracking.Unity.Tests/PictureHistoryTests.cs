// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

#pragma warning disable CS0169, CS0649

namespace UniversalHeadTracking.Unity.Tests
{
    // Shown the turned camera, a motion blur that works from the camera's own matrix smears a flat game's picture as
    // the head turns, which it did not do before.
    public class PictureHistoryTests
    {
        private struct Matrix4x4
        {
        }

        private class CameraMotionBlur
        {
            private Matrix4x4 prevViewProjMat;
            public float velocityScale;
        }

        private sealed class TacCameraMotionBlur : CameraMotionBlur
        {
        }

        private sealed class Stereo
        {
            private Matrix4x4[] prevStereoViewProjMat;
        }

        private sealed class Smaa
        {
            private Matrix4x4 m_PreviousViewProjectionMatrix;
        }

        private sealed class AntiAliasing
        {
            private Smaa m_SMAA;
        }

        private sealed class Volumetric
        {
            public Matrix4x4 LastMatrixVP;
        }

        private sealed class SunShafts
        {
            private Matrix4x4 frustumCorners;
            private float lastIntensity;
            private SunShafts previous;
        }

        [Theory]
        [InlineData(typeof(CameraMotionBlur), true)]
        [InlineData(typeof(TacCameraMotionBlur), true)]
        [InlineData(typeof(Stereo), true)]
        [InlineData(typeof(AntiAliasing), true)]
        [InlineData(typeof(Volumetric), true)]
        [InlineData(typeof(SunShafts), false)]
        public void Is_told_by_the_matrix_it_keeps(Type effect, bool kept) => Assert.Equal(kept, PictureHistory.KeptBy(effect));
    }
}
