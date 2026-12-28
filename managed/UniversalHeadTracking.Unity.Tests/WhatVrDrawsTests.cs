// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;
using System.IO;
using System.Runtime.CompilerServices;
using System.Text.RegularExpressions;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class WhatVrDrawsTests
    {
        private static readonly List<string> None = new List<string>();

        // R.E.P.O.: its cameras all draw into a texture, so none is on the screen, and its log said flat in a headset
        // that was shown both eyes.
        [Fact]
        public void ASceneDrawnByHandIsNotCalledFlat()
        {
            var views = new List<string> { "Camera Main (by hand)", "Camera Top (by hand)" };
            Assert.Equal("vr: drawn for each eye: Camera Main (by hand), Camera Top (by hand); the HUD's: none", WhatVrDraws.Line(views, None, true));
        }

        [Fact]
        public void NoViewsAreFlat()
        {
            Assert.Equal("vr: no camera draws a scene across the screen, so the picture is flat; the cameras: UICamera", WhatVrDraws.Line(None, new List<string> { "UICamera" }, false));
        }

        [Fact]
        public void AnotherCamerasSceneIsFlat()
        {
            Assert.Equal("vr: the scene is not drawn by the camera the head moves, so the picture is flat; what draws it: Cutscene", WhatVrDraws.Line(new List<string> { "Cutscene" }, None, false));
        }

        [Fact]
        public void TheSeamTakesItsLineFromHere()
        {
            string vr = File.ReadAllText(Path.GetFullPath(Path.Combine(Path.GetDirectoryName(Here()), "..", "UniversalHeadTracking.Unity", "Seams", "Vr.cs")));
            Assert.Matches(new Regex(@"void Say\(int scene, bool ours\)[^}]*WhatVrDraws\.Line\(views, hud, ours\)", RegexOptions.Singleline), vr);
            Assert.DoesNotContain("no camera draws a scene", vr);
        }

        private static string Here([CallerFilePath] string here = "") => here;
    }
}
