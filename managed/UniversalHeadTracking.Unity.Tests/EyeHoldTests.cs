// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.IO;
using System.Runtime.CompilerServices;
using UniversalHeadTracking.Unity.Profiles;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    // Green Hell's shadows had other dots in each eye (2026-12-28).
    public class EyeHoldTests
    {
        private enum Samples { Few, Many }

        private class Base
        {
#pragma warning disable CS0649
            public float noise = 1f;
            private bool early = true;
            public Samples samples;
            public int count = 32;
            public string label;
#pragma warning restore CS0649
            public bool Early => early;
            public float Read;
            public float SetsNoise = -1f;

            public void Update()
            {
                Read = noise;
                if (SetsNoise >= 0) noise = SetsNoise;
            }

            public void Twice() { }
            public void Twice(int times) { }
        }

        private sealed class Shadows : Base
        {
            public System.Collections.IEnumerator Later() { yield return noise; }
            public async System.Threading.Tasks.Task LaterToo() { await System.Threading.Tasks.Task.Yield(); }
        }

        private sealed class SpotShadows : Base { }

        private static EyeHold Of(string member, object value, out string refused, string during = "Update", string type = "Shadows") =>
            EyeHold.Of(new StereoHold { Type = type, Member = member, Value = value, During = during }, n => n == "Shadows" ? typeof(Shadows) : null, out refused);

        private static EyeHold Of(string member, object value)
        {
            EyeHold h = Of(member, value, out string refused);
            Assert.Null(refused);
            return h;
        }

        // What the patch does around the game's method.
        private static void Run(EyeHold h, Base on)
        {
            object[] own = EyeHold.TakeOn(new List<EyeHold> { h }, on);
            h.During.Invoke(on, null);
            EyeHold.PutBack(new List<EyeHold> { h }, on, own);
        }

        [Fact]
        public void The_method_reads_the_held_value_and_the_field_is_the_games_again_after()
        {
            var s = new Shadows();
            Run(Of("noise", 0L), s);
            Assert.Equal(0f, s.Read);
            Assert.Equal(1f, s.noise);
        }

        [Fact]
        public void A_value_the_game_sets_in_the_middle_of_VR_is_its_own_from_then_on()
        {
            var s = new Shadows();
            EyeHold h = Of("noise", 0L);
            Run(h, s);
            s.noise = 0.7f;
            Run(h, s);
            Assert.Equal(0f, s.Read);
            Assert.Equal(0.7f, s.noise);
            s.SetsNoise = 0.4f;
            Run(h, s);
            Assert.Equal(0f, s.Read);
            Assert.Equal(0.4f, s.noise);
        }

        [Fact]
        public void A_new_level_has_a_component_of_its_own()
        {
            Shadows one = new Shadows { noise = 0.5f }, two = new Shadows { noise = 0.9f };
            EyeHold h = Of("noise", 0L);
            Run(h, one);
            Run(h, two);
            Assert.Equal(0f, two.Read);
            Assert.Equal(0.5f, one.noise);
            Assert.Equal(0.9f, two.noise);
        }

        [Fact]
        public void Another_type_with_the_same_method_from_the_same_base_keeps_its_value()
        {
            var spot = new SpotShadows();
            Run(Of("noise", 0L), spot);
            Assert.Equal(1f, spot.Read);
            Assert.Equal(1f, spot.noise);
        }

        [Fact]
        public void Two_holds_of_one_field_leave_the_games_value()
        {
            var s = new Shadows();
            var both = new List<EyeHold> { Of("noise", 0L), Of("noise", 5L) };
            object[] own = EyeHold.TakeOn(both, s);
            Assert.Equal(5f, s.noise);
            EyeHold.PutBack(both, s, own);
            Assert.Equal(1f, s.noise);
        }

        [Fact]
        public void Bools_enums_and_whole_numbers_are_held_too()
        {
            var s = new Shadows();
            var all = new List<EyeHold> { Of("early", false), Of("samples", "Many"), Of("count", 64L) };
            object[] own = EyeHold.TakeOn(all, s);
            Assert.False(s.Early);
            Assert.Equal(Samples.Many, s.samples);
            Assert.Equal(64, s.count);
            EyeHold.PutBack(all, s, own);
            Assert.True(s.Early);
            Assert.Equal(Samples.Few, s.samples);
            Assert.Equal(32, s.count);
        }

        [Fact]
        public void What_the_game_does_not_have_is_refused_with_the_reason()
        {
            Assert.Null(Of("noise", 0L, out string refused, type: "Gone"));
            Assert.Equal("the game has no type Gone, or more than one", refused);
            Assert.Null(Of("grain", 0L, out refused));
            Assert.EndsWith("Shadows has no field grain", refused);
            Assert.Null(Of("noise", 0L, out refused, during: "LateUpdate"));
            Assert.EndsWith("Shadows has no method LateUpdate that can be followed", refused);
            Assert.Null(Of("noise", 0L, out refused, during: "Twice"));
            Assert.EndsWith("has more than one Twice", refused);
            foreach (string later in new[] { "Later", "LaterToo" })
            {
                Assert.Null(Of("noise", 0L, out refused, during: later));
                Assert.StartsWith(later + " goes on after it has returned", refused);
            }
            foreach ((string member, object value) in new[] { ("noise", (object)true), ("noise", "Many"), ("early", 0L), ("samples", "Most"), ("samples", 1L), ("count", 0.5), ("count", 1L << 40), ("label", "a") })
            {
                Assert.Null(Of(member, value, out refused));
                Assert.StartsWith(member + " is a ", refused);
            }
        }

        [Fact]
        public void The_profile_names_the_field_its_value_and_the_method_that_reads_it()
        {
            List<StereoHold> holds = Parse("{ field = \"Game.Shadows.noise\", value = 0.5, during = \"Update\" }, { field = \"Shadows.samples\", value = \"Many\", during = \"OnPreRender\" }");
            Assert.Equal(2, holds.Count);
            Assert.Equal("Game.Shadows", holds[0].Type);
            Assert.Equal("noise", holds[0].Member);
            Assert.Equal(0.5, holds[0].Value);
            Assert.Equal("Update", holds[0].During);
            Assert.Equal("Many", holds[1].Value);
            Assert.Empty(Profile.Parse("schema = 1\n", "s.toml").Stereo.Holds);
            foreach (string bad in new[]
            {
                "{ field = \"noise\", value = 0, during = \"Update\" }", "{ value = 0, during = \"Update\" }", "{ field = \"Shadows.noise\", during = \"Update\" }",
                "{ field = \"Shadows.noise\", value = 0 }", "{ field = \"Shadows.noise\", value = [0], during = \"Update\" }", "{ field = \"Shadows.noise\", value = 0, during = \"Shadows.Update\" }",
                "{ field = \"Shadows.noise\", value = 0, during = \"Update\", unless = 1 }", "3",
                "{ field = \"Shadows.noise\", value = 0, during = \"Update\" }, { field = \"Shadows.noise\", value = 1, during = \"Update\" }",
            })
                Assert.Contains("s.toml", Assert.Throws<ProfileException>(() => Parse(bad)).Message);
            Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[stereo]\nhold = 3\n", "s.toml"));
        }

        private static List<StereoHold> Parse(string holds) => Profile.Parse("schema = 1\n[stereo]\nhold = [" + holds + "]\n", "s.toml").Stereo.Holds;

        [Fact]
        public void Green_Hells_shadows_have_no_noise_in_a_headset()
        {
            StereoHold h = Assert.Single(FirstPersonHoldTests.Shipped("GH.toml").Stereo.Holds);
            Assert.Equal("NGSS_Directional", h.Type);
            Assert.Equal("BANDING_NOISE_VALUE", h.Member);
            Assert.Equal(0L, h.Value);
            Assert.Equal("Update", h.During);
        }

        // The host needs Unity and the patches need Harmony, neither of which is here, so their source is read.
        [Fact]
        public void It_is_held_only_while_the_eyes_of_a_headset_are_drawn()
        {
            string host = Source("Host.cs"), holds = Source("Runtime/EyeHolds.cs");
            string draw = host.Substring(host.IndexOf("void TurnOffWhileEyesDraw(bool inside)", StringComparison.Ordinal));
            Assert.Contains("_eyeHolds.Hold(inside);", draw.Substring(0, draw.IndexOf("else _withoutInside.Restore();", StringComparison.Ordinal)));
            Assert.Contains("TurnOffWhileEyesDraw(inside && _vr.Up && _rig.Inside);", host);
            Assert.Contains("_eyeHolds?.Dispose();", host.Substring(host.IndexOf("void OnDestroy()", StringComparison.Ordinal)));
            Assert.Contains("_eyeHolds?.Hold(false);", host.Substring(host.IndexOf("LogFirst(\"LateUpdate\", e);", StringComparison.Ordinal), 200));
            Assert.Contains("_eyeHolds?.Hold(false);", host.Substring(host.IndexOf("LogFirst(\"frame tick\", e);", StringComparison.Ordinal), 100));
            Assert.Matches(@"void Hold\(bool on\)\s*\{\s*_on = on;", holds);
            Assert.Contains("__state = _on && ByMethod.TryGetValue(__originalMethod, out List<EyeHold> all) ? EyeHold.TakeOn(all, __instance) : null;", holds);
            Assert.Contains("if (__state != null) EyeHold.PutBack(ByMethod[__originalMethod], __instance, __state);", holds);
            Assert.Contains("_harmony.UnpatchAll(HarmonyId);", holds);
            Assert.Contains("finalizer: Own(nameof(Finalizer))", holds);
            Assert.Contains("\"vr: \" + _profile + \": [stereo] hold \" + name + \" refused: \" + refused", holds);
            Assert.Contains("new EyeHolds(_profile.Stereo.Holds, _types, _profile.Source)", host);
        }

        private static string Source(string file, [CallerFilePath] string here = "") =>
            File.ReadAllText(Path.Combine(Path.GetDirectoryName(here), "..", "UniversalHeadTracking.Unity", file)).Replace("\r\n", "\n");
    }
}
