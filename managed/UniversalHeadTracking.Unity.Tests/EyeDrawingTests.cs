// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class EyeDrawingTests
    {
        // 3D ends each frame before VR draws the eyes of the same one.
        [Fact]
        public void The_end_of_3Ds_frame_leaves_VRs_alone()
        {
            var stereo = new EyeDrawing(false);
            var vr = new EyeDrawing(true);
            stereo.Begin();
            Assert.True(EyeDrawing.Any);
            Assert.False(EyeDrawing.Inside);
            stereo.End();
            Assert.False(EyeDrawing.Any);

            vr.Begin();
            stereo.End();
            Assert.True(EyeDrawing.Any);
            Assert.True(EyeDrawing.Inside);
            vr.End();
            Assert.False(EyeDrawing.Any);
            Assert.False(EyeDrawing.Inside);
        }
    }
}
