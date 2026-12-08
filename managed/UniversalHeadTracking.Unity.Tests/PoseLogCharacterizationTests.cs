// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;
using CameraUnlock.Core.Ads;
using UniversalHeadTracking.Unity.Pose;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class PoseLogCharacterizationTests
    {
        private static HeadPose Pose() => new HeadPose { Yaw = 20, Pitch = 10, Roll = 5, X = 0.1f, Y = 0.05f, Z = 0.02f };

        // The lines format their numbers in the thread's culture, so the expected ones do too.
        private static string D(double degrees) => degrees.ToString("0.0");

        private static string Scaled(string against) =>
            "zoom: drawn at " + D(45) + " degrees against " + D(90) + " (" + against + "), the head pose scaled by " + 0.41f.ToString("0.00");

        private sealed class Shaped
        {
            public readonly List<string> Lines = new List<string>();
            public readonly PoseShaper Shaper = new PoseShaper();
            private ulong _nowMs;

            public Shaped()
            {
                Shaper.Log = Lines.Add;
            }

            public string[] Frame(double fovDeg, bool aiming = false, double seconds = 0.1)
            {
                Lines.Clear();
                HeadPose h = Pose();
                Shaper.Shape(ref h, true, aiming, fovDeg, seconds, _nowMs);
                _nowMs += (ulong)(seconds * 1000);
                return Lines.ToArray();
            }
        }

        [Fact]
        public void Zoom_says_when_the_scale_changes_and_why_it_is_full()
        {
            var s = new Shaped();
            s.Shaper.ZoomBase = 90;
            Assert.Empty(s.Frame(90));
            Assert.Equal(new[] { Scaled("the game's setting") }, s.Frame(45));
            Assert.Empty(s.Frame(44));
            Assert.Equal(new[] { "zoom: drawn at " + D(90) + " degrees against " + D(90) + ", not narrower, the head pose at full scale" }, s.Frame(90));
            Assert.Empty(s.Frame(90));
            Assert.Equal(new[] { Scaled("the game's setting") }, s.Frame(45));

            s.Shaper.Zoom = false;
            Assert.Equal(new[] { "zoom: compensation off, the head pose at full scale" }, s.Frame(45));
            Assert.Empty(s.Frame(45));
            s.Shaper.Zoom = true;
            Assert.Equal(new[] { Scaled("the game's setting") }, s.Frame(45));

            s.Shaper.OwnFov = true;
            Assert.Equal(new[] { "zoom: drawn at " + D(45) + " degrees, first person's own, the head pose at full scale" }, s.Frame(45));
            s.Shaper.OwnFov = false;
            Assert.Equal(new[] { Scaled("the game's setting") }, s.Frame(45));

            Assert.Equal(new[] { "zoom: no FOV read, the head pose at full scale" }, s.Frame(0));
        }

        [Fact]
        public void Zoom_names_the_fov_drawn_at_longest_where_the_game_has_no_setting()
        {
            var s = new Shaped();
            Assert.Empty(s.Frame(90, seconds: 1.0));
            Assert.Equal(new[] { Scaled("the FOV drawn at longest") }, s.Frame(45));
        }

        [Fact]
        public void Zoom_says_when_it_has_no_reference()
        {
            var s = new Shaped();
            s.Shaper.Aims = true;
            s.Shaper.ZoomBase = 90;
            Assert.Equal(new[] { "ads: sights up (Aim mode: sights locked), the lean eases out", Scaled("the game's setting") }, s.Frame(45, aiming: true));
            s.Shaper.ZoomBase = 0;
            Assert.Equal(new[] { "zoom: no reference FOV yet, the head pose at full scale" }, s.Frame(45, aiming: true));
        }

        [Theory]
        [InlineData(AimMode.SightsLocked, false, "the lean eases out", "the lean eases back in")]
        [InlineData(AimMode.StockSights, false, "the turn and the lean ease out", "the turn and the lean ease back in")]
        [InlineData(AimMode.FreeLookMarker, false, "the lean stays", "the lean stays")]
        [InlineData(AimMode.TrueFreeLook, false, "the lean stays", "the lean stays")]
        [InlineData(AimMode.SightsLocked, true, "the lean across the view goes to the eye and weapon together out", "the lean across the view goes to the eye and weapon together back in")]
        [InlineData(AimMode.StockSights, true, "the turn and the lean ease out", "the turn and the lean ease back in")]
        [InlineData(AimMode.TrueFreeLook, true, "the lean stays", "the lean stays")]
        public void The_sights_going_up_and_down_are_said_once_each(AimMode mode, bool rig, string up, string down)
        {
            var s = new Shaped();
            s.Shaper.Zoom = false;
            s.Shaper.Aims = true;
            s.Shaper.AimMode = mode;
            s.Shaper.AdsRig = rig;
            Assert.Empty(s.Frame(60));
            Assert.Equal(new[] { "ads: sights up (" + AimModes.Label(mode) + "), " + up }, s.Frame(60, aiming: true));
            Assert.Empty(s.Frame(60, aiming: true));
            Assert.Equal(new[] { "ads: sights down (" + AimModes.Label(mode) + "), " + down }, s.Frame(60));
            Assert.Empty(s.Frame(60));
        }

        [Fact]
        public void A_profile_that_does_not_tell_when_the_player_aims_says_nothing_of_sights()
        {
            var s = new Shaped();
            s.Shaper.Zoom = false;
            Assert.Empty(s.Frame(60, aiming: true));
            Assert.Empty(s.Frame(60));
        }

        private static string[] Drawn(FovOverride o, List<string> lines, double gameDeg, double targetDeg)
        {
            lines.Clear();
            o.Draw(gameDeg, targetDeg, false, 0.1);
            return lines.ToArray();
        }

        private static string At(double baseDeg, string from, double targetDeg = 90) =>
            "fov: the view at GameFov " + D(targetDeg) + " vertical for the game's own " + D(baseDeg) + " (" + from + "); zoomed views keep their ratio";

        [Fact]
        public void GameFov_says_what_the_view_is_drawn_at_once_for_each_change()
        {
            var lines = new List<string>();
            var o = new FovOverride("the view", null) { Log = lines.Add };
            Assert.Equal(new[] { "fov: the view at the game's own field of view" }, Drawn(o, lines, 60, 0));
            Assert.Empty(Drawn(o, lines, 60, 0));
            Assert.Equal(new[] { At(60, "the FOV drawn at longest") }, Drawn(o, lines, 60, 90));
            Assert.Empty(Drawn(o, lines, 60, 90));
            Assert.Equal(new[] { At(60, "the FOV drawn at longest", 80) }, Drawn(o, lines, 60, 80));
            o.Base = 70;
            Assert.Equal(new[] { At(70, "its setting", 80) }, Drawn(o, lines, 60, 80));

            string unread = "fov: GameFov " + D(80) + " not applied to the view: the game's FOV did not read";
            Assert.Equal(new[] { unread }, Drawn(o, lines, double.NaN, 80));
            Assert.Empty(Drawn(o, lines, 0, 80));
            Assert.Empty(Drawn(o, lines, 60, 80));
            Assert.Equal(new[] { unread }, Drawn(o, lines, 180, 80));

            Assert.Equal(new[] { "fov: the view at the game's own field of view" }, Drawn(o, lines, 60, 0));
        }

        [Fact]
        public void A_kept_game_fov_is_said_with_the_profiles_reason_for_each_GameFov()
        {
            var lines = new List<string>();
            var o = new FovOverride("the view", "the game draws its HUD for it") { Log = lines.Add };
            string kept = "fov: the view at the game's own field of view whatever GameFov says (";
            Assert.Equal(new[] { kept + D(90) + "): the profile keeps it: the game draws its HUD for it" }, Drawn(o, lines, 60, 90));
            Assert.Empty(Drawn(o, lines, 60, 90));
            Assert.Equal(new[] { kept + D(0) + "): the profile keeps it: the game draws its HUD for it" }, Drawn(o, lines, 60, 0));
        }

        [Fact]
        public void First_persons_own_fov_is_said_once_the_swoop_has_landed()
        {
            var lines = new List<string>();
            var o = new FovOverride("the view", null) { Log = lines.Add };
            o.SetOwn(50, 0.5);
            Assert.Empty(Drawn(o, lines, 60, 90));
            o.SetOwn(50, 7);
            Assert.Equal(new[] { At(50, "first person's own") }, Drawn(o, lines, 60, 90));
            Assert.Equal(50.0, o.LastBase, 9);
            o.SetOwn(50, -1);
            Assert.Equal(new[] { At(60, "the FOV drawn at longest") }, Drawn(o, lines, 60, 90));
        }
    }
}
