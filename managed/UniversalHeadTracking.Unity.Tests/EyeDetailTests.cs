// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.IO;
using System.Linq;
using System.Runtime.CompilerServices;
using System.Text.RegularExpressions;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class EyeDetailTests
    {
        private float _bias = 1.5f;
        private readonly EyeDetail _detail;

        public EyeDetailTests()
        {
            _detail = new EyeDetail(() => _bias, v => _bias = v);
        }

        // What Unity compares with a level's threshold, for a mesh of one metre.
        private double Fills(double metres, double field) => _bias * 0.5 / (metres * Math.Tan(field * Math.PI / 360));

        [Theory]
        [InlineData(60, 97)]
        [InlineData(45, 110)]
        [InlineData(75, 90)]
        public void A_mesh_changes_its_level_as_far_away_as_on_a_flat_screen(double game, double eye)
        {
            double flat = Fills(4.2, game);
            Assert.True(Fills(4.2, eye) < flat * 0.95);
            _detail.Hold(game, eye);
            Assert.Equal(flat, Fills(4.2, eye), 5);
            _detail.GiveBack();
            Assert.Equal(1.5f, _bias);
        }

        [Fact]
        public void An_eye_that_sees_less_than_the_game_takes_no_detail_away()
        {
            _detail.Hold(110, 97);
            Assert.Equal(1.5f, _bias);
        }

        [Fact]
        public void What_the_game_sets_while_the_eyes_are_drawn_stays()
        {
            _detail.Hold(60, 97);
            _bias = 2f;
            _detail.GiveBack();
            Assert.Equal(2f, _bias);
        }

        [Fact]
        public void A_frame_that_never_gave_it_back_does_not_raise_it_twice()
        {
            _detail.Hold(60, 97);
            float ours = _bias;
            _detail.Hold(60, 97);
            Assert.Equal(ours, _bias);
            _detail.GiveBack();
            Assert.Equal(1.5f, _bias);
        }

        [Theory]
        // The slider went from 95 to 60 with the headset on, where 95 was the last that was learnt.
        [InlineData(60, 0, 95, false, 60)]
        [InlineData(20, 0, 60, true, 60)]
        [InlineData(20, 0, 0, true, 20)]
        [InlineData(20, 70, 60, true, 70)]
        [InlineData(75, 70, 60, false, 70)]
        public void The_games_field_is_the_one_it_has_now_without_a_zoom(double camera, double setting, double learnt, bool aiming, double field)
        {
            Assert.Equal(field, EyeDetail.GameField(camera, setting, learnt, aiming));
        }

        [Fact]
        public void Green_Hell_has_it_and_the_host_hands_it_over()
        {
            string profile = File.ReadAllText(Root("native", "unity", "profiles", "GH.toml"));
            Assert.True(UniversalHeadTracking.Unity.Profiles.Profile.Parse(profile, "GH.toml").Vr.FlatDetail);
            Assert.Matches(@"_vr = new Vr\([^;]*FlatDetail = _profile\.Vr\.FlatDetail[^;]*;", File.ReadAllText(Root("managed", "UniversalHeadTracking.Unity", "Host.cs")));
        }

        private static string Root(params string[] to) => Path.Combine(new[] { Here(), "..", ".." }.Concat(to).ToArray());
        private static string Here([CallerFilePath] string here = "") => Path.GetDirectoryName(here);

        // Both eyes have the one bias, the glass is zoomed as on a flat screen, and a picture that throws leaves the game its own.
        [Fact]
        public void The_eyes_are_drawn_with_it_and_the_glass_without()
        {
            string body = DrawEyes();
            int hold = body.IndexOf("_detail?.Hold(", StringComparison.Ordinal), eyes = body.IndexOf("eachEye();", StringComparison.Ordinal);
            int back = body.IndexOf("_detail?.GiveBack();", StringComparison.Ordinal), glass = body.IndexOf("TryGlass(", StringComparison.Ordinal);
            int last = body.LastIndexOf("_detail?.GiveBack();", StringComparison.Ordinal), always = body.LastIndexOf("finally", StringComparison.Ordinal);
            Assert.Contains("_detail?.Hold(unzoomed, Mathf.Max(FieldOfView(0,", body);
            Assert.True(hold > 0 && hold < body.IndexOf("rig.LookFrom(", StringComparison.Ordinal), "DrawEyes does not hold the bias before the eyes");
            Assert.True(back > eyes && back < glass, "the glass is drawn with the eyes' bias");
            Assert.True(always > glass && last > always, "the bias is not given back when a picture throws");
        }

        private static string DrawEyes()
        {
            string source = File.ReadAllText(Root("managed", "UniversalHeadTracking.Unity", "Seams", "Vr.cs"));
            Match draw = Regex.Match(source, @"bool DrawEyes\(.*?\)\s*\{(.*?)\r?\n        \}", RegexOptions.Singleline);
            Assert.True(draw.Success, "Vr.cs has no DrawEyes");
            return draw.Groups[1].Value;
        }

        [Fact]
        public void It_is_given_back_once()
        {
            _detail.Hold(60, 97);
            float ours = _bias;
            _detail.GiveBack();
            _bias = ours;
            _detail.GiveBack();
            Assert.Equal(ours, _bias);
        }
    }
}
