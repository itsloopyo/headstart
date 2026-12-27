// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.IO;
using System.Runtime.CompilerServices;
using System.Text.RegularExpressions;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    // Green Hell's sun rays turned the wrong way with the head: Unity runs OnRenderImage after onPostRender, where the
    // pose comes off, so the effect asked a straight camera where the sun is (seen 2026-12-27).
    public class DrawnViewsTests
    {
        private readonly DrawnViews<string, string> _views = new DrawnViews<string, string>();

        [Fact]
        public void An_effect_after_the_render_sees_what_the_camera_drew_with()
        {
            _views.Starts("camera");
            _views.Ends("camera", "turned");
            Assert.True(_views.Enter("camera", out string view));
            Assert.Equal("turned", view);
            Assert.True(_views.On("camera"));
            Assert.False(_views.On("another"));
            _views.Leave();
            Assert.False(_views.On("camera"));
        }

        [Fact]
        public void Each_eye_has_its_own()
        {
            foreach (string eye in new[] { "left", "right" })
            {
                _views.Starts("camera");
                _views.Ends("camera", eye);
                Assert.True(_views.Enter("camera", out string view));
                Assert.Equal(eye, view);
                _views.Leave();
            }
        }

        [Fact]
        public void An_effect_in_the_middle_of_the_next_render_does_not_get_the_last_ones()
        {
            _views.Ends("camera", "last");
            _views.Starts("camera");
            Assert.False(_views.Enter("camera", out _));
        }

        [Fact]
        public void An_effect_that_calls_its_base_enters_once()
        {
            _views.Ends("camera", "turned");
            Assert.True(_views.Enter("camera", out _));
            Assert.False(_views.Enter("camera", out _));
            Assert.True(_views.On("camera"));
        }

        [Fact]
        public void A_camera_that_drew_without_the_pose_is_left_alone()
        {
            Assert.False(_views.Enter("camera", out _));
        }

        [Fact]
        public void A_camera_that_is_gone_is_forgotten()
        {
            _views.Ends("camera", "turned");
            _views.Forget(c => c == "camera");
            Assert.False(_views.Enter("camera", out _));
        }

        [Fact]
        public void The_host_reads_the_drawn_view_before_anything_comes_off_the_camera()
        {
            Match after = Regex.Match(Source("Host.cs"), @"void AfterCameraRender\(Camera cam\)\s*\{(.*?)\n        \}", RegexOptions.Singleline);
            Assert.True(after.Success, "Host.cs has no AfterCameraRender");
            string body = after.Groups[1].Value;
            int read = body.IndexOf("ImageEffects.Ends(", StringComparison.Ordinal);
            Assert.True(read >= 0, "AfterCameraRender does not keep what the camera drew with");
            Assert.True(body.IndexOf("InStereo(", StringComparison.Ordinal) > read, "3D takes its move off first");
            Assert.True(body.IndexOf("OnPostRender(", StringComparison.Ordinal) > read, "the pose comes off first");
        }

        private static string Source(string file, [CallerFilePath] string here = "") =>
            File.ReadAllText(Path.GetFullPath(Path.Combine(Path.GetDirectoryName(here), "..", "UniversalHeadTracking.Unity", file)));
    }
}
