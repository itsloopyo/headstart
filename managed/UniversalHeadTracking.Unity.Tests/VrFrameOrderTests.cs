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

        // Unity 4's frame tick is inside its camera loop, where a camera that has just been turned on does not draw. The one
        // that clears never did, and the headset's HUD was the last frame 3D had left on the screen (Tesla Effect, 2026-12-30).
        [Fact]
        public void TheScreenIsClearedWhereTheClearingCameraComesTooLate()
        {
            Assert.Contains("TickBeforeCameras => false;", Read("..", "UniversalHeadTracking.Unity.Legacy", "Seams", "Engine.cs"));
            Match clear = Regex.Match(Read("..", "UniversalHeadTracking.Unity", "Seams", "ScreenCameras.cs"), @"void ClearAt\(.*?\n        \}", RegexOptions.Singleline);
            Assert.True(clear.Success, "ScreenCameras.cs has no ClearAt");
            Assert.Contains("if (!Engine.TickBeforeCameras) RenderTextures.ClearScreen();", clear.Value);
        }

        private static string Read(string up, string project, string folder, string file, [CallerFilePath] string here = "") =>
            File.ReadAllText(Path.GetFullPath(Path.Combine(Path.GetDirectoryName(here), up, project, folder, file)));
    }
}
