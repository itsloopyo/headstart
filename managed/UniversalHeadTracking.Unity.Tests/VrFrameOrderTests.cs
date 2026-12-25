// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.IO;
using System.Runtime.CompilerServices;
using System.Text.RegularExpressions;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class VrFrameOrderTests
    {
        private static string Source([CallerFilePath] string here = "") =>
            File.ReadAllText(Path.GetFullPath(Path.Combine(Path.GetDirectoryName(here), "..", "UniversalHeadTracking.Unity", "Host.Vr.cs")));

        // Handing a picture over moves the HUD's panel to where the next frame has it (native/common/src/unity_vr_frames.cpp,
        // Queue). With hold = "frame" the camera keeps the panel's view until the host's next LateUpdate, and what the game's
        // scripts put on the HUD before that was off by as far as the panel swings in a frame when the view was held first.
        [Fact]
        public void TheHudsViewIsHeldOnlyOnceThePictureHasGoneOut()
        {
            Match draw = Regex.Match(Source(), @"void DrawVr\(\)\s*\{(.*?)\n        \}", RegexOptions.Singleline);
            Assert.True(draw.Success, "Host.Vr.cs has no DrawVr");
            string body = draw.Groups[1].Value;
            int shown = body.IndexOf("_vr.ShowWorld(", StringComparison.Ordinal);
            Assert.True(shown >= 0, "DrawVr hands no picture over");
            Assert.True(body.IndexOf("_rig.Hold()", StringComparison.Ordinal) > shown, "DrawVr holds the view before the picture has gone out");
        }
    }
}
