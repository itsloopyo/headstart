// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class PipelinesTests
    {
        [Theory]
        [InlineData("HDRenderPipelineAsset", true, true)]
        // Before Unity 2019.1 a pipeline does not say when a round has drawn.
        [InlineData("HDRenderPipelineAsset", false, false)]
        // URP hands over what a camera draws before it says that the camera is done.
        [InlineData("UniversalRenderPipelineAsset", true, false)]
        [InlineData(null, true, false)]
        public void A_cameras_pose_stays_on_until_HDRP_has_drawn_with_it(string asset, bool saysOfRounds, bool stays) =>
            Assert.Equal(stays, Pipelines.DrawsAfterItsEnd(asset, saysOfRounds));
    }
}
