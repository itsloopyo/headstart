// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using UniversalHeadTracking.Unity.Profiles;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    [Collection("MemberPath statics")]
    public class UnderGlassTests
    {
        private sealed class Part : IHudPart
        {
            public float X = 5, Y = 72;
            public string Cannot;
            public bool Throws;
            public int Puts;
            public object Thing => this;
            public string Name => "SigScopeDisplay";
            public void At(out float x, out float y) => (x, y) = (X, Y);
            public void Put(float x, float y) => (X, Y, Puts) = (x, y, Puts + 1);
            /// <summary>What drawing it does to a place in Unity.</summary>
            public void Drift(float by) => (X, Y) = (X + by, Y + by);
            public string Down(float screens, out float y)
            {
                y = -1080 * screens;
                return Throws ? throw new InvalidOperationException("no canvas") : Cannot;
            }
        }

        private sealed class Roots : IPathRoots
        {
            public object Found;

            public bool TryGetRoot(string name, out object value) => (value = Found) != null;
        }

        private readonly Part _part = new Part();
        private readonly Roots _roots = new Roots();
        private readonly UnderGlass _under;

        public UnderGlassTests()
        {
            _roots.Found = _part;
            _under = new UnderGlass(new List<UnderGlassSection> { new UnderGlassSection { Path = MemberPath.Parse("$hud"), Top = 0.25 } }, _roots, new TypeIndex(), v => v as IHudPart);
        }

        [Fact]
        public void It_stands_lower_as_each_frame_is_drawn_and_the_game_finds_it_in_its_own_place()
        {
            for (int frame = 0; frame < 3; frame++)
            {
                _under.Move(0.484375f);
                Assert.Equal(-198f, _part.Y);
                _under.PutBack();
                Assert.Equal(72f, _part.Y);
            }
        }

        [Fact]
        public void Once_the_glass_is_down_nothing_of_it_is_touched()
        {
            _under.Move(0.484375f);
            _under.PutBack();
            int puts = _part.Puts;
            _under.PutBack();
            Assert.Equal(puts, _part.Puts);
        }

        // The frame's end is not reached when the game skips it, as while it is minimised.
        [Fact]
        public void A_frame_that_never_ended_does_not_move_it_twice()
        {
            _under.Move(0.484375f);
            _under.PutBackLeftover();
            Assert.Equal(72f, _part.Y);
            _under.Move(0.484375f);
            Assert.Equal(-198f, _part.Y);
            _under.PutBack();
            Assert.Equal(72f, _part.Y);
        }

        // Outer Wilds' frequency went 193.6 lower with each of five frames, and was still there once VR was off.
        [Theory]
        [InlineData(0.00001f)]
        [InlineData(-0.004f)]
        [InlineData(3f)]
        [InlineData(-3f)]
        public void A_place_that_reads_otherwise_once_drawn_is_put_back_all_the_same(float drift)
        {
            for (int frame = 0; frame < 100; frame++)
            {
                _under.Move(0.484375f);
                _part.Drift(drift);
                _under.PutBack();
                Assert.Equal(72f, _part.Y);
            }
        }

        [Fact]
        public void A_hair_lost_in_every_frame_does_not_add_up()
        {
            for (int frame = 0; frame < 1000; frame++)
            {
                _under.Move(0.484375f);
                Assert.Equal(-198f, _part.Y);
                _under.PutBack();
                Assert.Equal((5f, 72f), (_part.X, _part.Y));
                _part.Drift(0.001f);
            }
        }

        [Fact]
        public void Where_the_game_puts_it_between_two_frames_is_its_place_from_then_on()
        {
            _under.Move(0.484375f);
            _under.PutBack();
            _part.Y = 100;
            _under.Move(0.484375f);
            Assert.Equal(-170f, _part.Y);
            _under.PutBack();
            Assert.Equal(100f, _part.Y);
        }

        [Fact]
        public void The_game_can_slide_it_slowly()
        {
            for (int frame = 0; frame < 100; frame++)
            {
                _under.Move(0.484375f);
                _under.PutBack();
                _part.Drift(0.25f);
            }
            Assert.Equal((30f, 97f), (_part.X, _part.Y));
        }

        [Fact]
        public void The_place_is_taken_anew_when_the_glass_comes_up_again()
        {
            _under.Move(0.484375f);
            _under.PutBack();
            _under.PutBack();
            _part.Y = 72.25f;
            _under.Move(0.484375f);
            _under.PutBack();
            Assert.Equal(72.25f, _part.Y);
        }

        [Fact]
        public void The_next_scenes_own_is_moved_and_the_last_ones_given_back()
        {
            _under.Move(0.484375f);
            var next = new Part();
            _roots.Found = next;
            _under.Move(0.484375f);
            Assert.Equal((72f, -198f), (_part.Y, next.Y));
            _under.PutBack();
            Assert.Equal(72f, next.Y);
        }

        [Fact]
        public void One_that_is_gone_or_cannot_be_moved_is_given_back()
        {
            _under.Move(0.484375f);
            _roots.Found = null;
            _under.Move(0.484375f);
            Assert.Equal(72f, _part.Y);
            _roots.Found = _part;
            _under.Move(0.484375f);
            _part.Cannot = "is under no canvas";
            _under.Move(0.484375f);
            Assert.Equal(72f, _part.Y);
        }

        // An aim above the HUD's middle has the glass clear of what is that far down.
        [Fact]
        public void What_the_glass_does_not_reach_stays()
        {
            _under.Move(0.1f);
            Assert.Equal(72f, _part.Y);
        }

        // The panel is 2.8 m wide and 2 m away. A head at the origin that looks along z sees a point of the world on it at
        // y / z of its height, and the aim is `downDeg` below the panel's middle.
        private static float Rim(float aspect, double downDeg)
        {
            double a = downDeg * Math.PI / 180;
            float cos = (float)Math.Cos(a), sin = (float)Math.Sin(a), perHeight = 2 / (2.8f / aspect / 2);
            return UnderGlass.RimOnHud(new[] { 0, perHeight, 0, 0 }, new[] { 0f, 0, 1, 0 }, new[] { 0f, 0, 0 }, new[] { 0, -sin, cos }, new[] { 0, cos, sin });
        }

        // Moved by a set amount for 16:9 and a level aim, the text was under the glass on a wider screen and with the aim a little down.
        [Theory]
        [InlineData(1920f / 1080, 0)]
        [InlineData(1920f / 1080, 10)]
        [InlineData(1920f / 1080, 20)]
        [InlineData(1920f / 1080, -10)]
        [InlineData(3440f / 1440, 0)]
        [InlineData(5120f / 1440, 0)]
        [InlineData(5120f / 1440, 20)]
        [InlineData(5120f / 1440, 40)]
        public void The_rim_is_fifteen_degrees_below_the_aim_on_every_screen(float aspect, double downDeg)
        {
            double metres = Rim(aspect, downDeg) * 2.8 / aspect;
            Assert.InRange(Math.Atan(metres / 2) * 180 / Math.PI, downDeg + 15, downDeg + 15.5);
        }

        [Fact]
        public void The_rim_of_an_aim_at_the_feet_is_sixty_degrees_down() =>
            Assert.InRange(Math.Atan(Rim(1920f / 1080, 85) * 1.575 / 2) * 180 / Math.PI, 59.9, 60.1);

        [Fact]
        public void One_that_throws_is_given_back_and_the_next_still_moves()
        {
            var next = new Part();
            var both = new UnderGlass(new List<UnderGlassSection> { new UnderGlassSection { Path = MemberPath.Parse("$hud"), Top = 0.25 }, new UnderGlassSection { Path = MemberPath.Parse("$next"), Top = 0.25 } }, new Two { One = _part, Next = next }, new TypeIndex(), v => v as IHudPart);
            both.Move(0.484375f);
            _part.Throws = true;
            both.Move(0.484375f);
            Assert.Equal((72f, -198f), (_part.Y, next.Y));
        }

        private sealed class Two : IPathRoots
        {
            public object One, Next;

            public bool TryGetRoot(string name, out object value) => (value = name == "next" || name == "$next" ? Next : One) != null;
        }

        // The end of the frame puts them back before anything else in it can throw, and a host that goes does too.
        [Fact]
        public void The_host_puts_them_back()
        {
            string host = Host();
            Assert.Matches(@"_modulesTicked = Time\.frameCount;[^}]*_underGlass\.PutBackLeftover\(\);\s*bool inside", host);
            Assert.Matches(@"FinishEachEye\(\);\s*try\s*\{\s*_underGlass\?\.PutBack\(\);", host);
            Assert.Matches(@"void OnDestroy\(\)\s*\{\s*UnhookFrameTick\(\);\s*_underGlass\?\.PutBack\(\);", host);
            Assert.Matches(@"if \(inside && _vr\.Up && _rig\.Inside && _vr\.GlassUp && _profile\.Vr\.UnderGlass\.Count > 0\) _underGlass\.Move\(", host);
        }

        private static string Host([System.Runtime.CompilerServices.CallerFilePath] string here = "") =>
            System.IO.File.ReadAllText(System.IO.Path.Combine(System.IO.Path.GetDirectoryName(here), "..", "UniversalHeadTracking.Unity", "Host.cs"));
    }
}
