// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;
using System.IO;
using System.Runtime.CompilerServices;
using UniversalHeadTracking.Unity.Profiles;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class FirstPersonHoldTests
    {
        private const string Body = "schema = 1\n[first_person]\nbody = \"a.b\"\n";
        private const string Controls = "[first_person.controls]\ncontrol = \"Game.Control\"\ncamera = \"cam\"\ndegrees_per_unit = 0.5\n";

        private static List<FirstPersonHold> Parse(string hold, string after = "") =>
            Profile.Parse(Body + "hold = [" + hold + "]\n" + after, "hold.toml").FirstPerson.Holds;

        [Fact]
        public void A_profile_without_hold_holds_nothing()
        {
            Assert.Empty(Profile.Parse(Body, "none.toml").FirstPerson.Holds);
        }

        [Fact]
        public void A_method_hold_reads_its_type_method_answer_and_what_lets_it_go()
        {
            FirstPersonHold h = Assert.Single(Parse("{ method = \"Game.Player.AlwaysFaceView\", value = true, unless = [\"Game.Player.local.Seated()\", \"Game.Gui.Open()\"] }"));
            Assert.True(h.IsMethod);
            Assert.Equal("Game.Player", h.Type);
            Assert.Equal("AlwaysFaceView", h.Member);
            Assert.Equal(true, h.Value);
            Assert.Equal(2, h.Unless.Count);
            Assert.Equal("Game.Player.local.Seated()", h.Unless[0].ToString());
            Assert.True(h.PushedOffAheadDeg < 0);
        }

        [Fact]
        public void Field_holds_read_a_bool_or_the_name_of_an_enum_value()
        {
            List<FirstPersonHold> holds = Parse("{ field = \"Walker.strafe\", value = false }, { field = \"Game.Mover.mode\", value = \"Strafe\" }");
            Assert.Equal(2, holds.Count);
            Assert.False(holds[0].IsMethod);
            Assert.Equal("Walker", holds[0].Type);
            Assert.Equal("strafe", holds[0].Member);
            Assert.Equal(false, holds[0].Value);
            Assert.Empty(holds[0].Unless);
            Assert.Equal("Game.Mover", holds[1].Type);
            Assert.Equal("Strafe", holds[1].Value);
            Assert.Empty(holds[1].WorldWhileHeld);
        }

        [Fact]
        public void A_field_hold_names_the_vectors_it_turns_into_the_world_while_held()
        {
            FirstPersonHold h = Assert.Single(Parse("{ field = \"Game.Mover.mode\", value = \"Strafe\", world_while_held = [\"move\", \"moveVelocity\"] }"));
            Assert.Equal(new[] { "move", "moveVelocity" }, h.WorldWhileHeld);
        }

        [Fact]
        public void A_scaled_method_hold_reads_its_factor_and_has_no_value()
        {
            FirstPersonHold h = Assert.Single(Parse("{ method = \"Game.Mover.Move\", scale = 4 }"));
            Assert.True(h.IsMethod);
            Assert.Equal("Move", h.Member);
            Assert.Equal(4, h.Scale);
            Assert.Null(h.Value);
            Assert.Equal(0, Assert.Single(Parse("{ method = \"Game.Player.Face\", value = true }")).Scale);
            Assert.Equal(0, h.MaxSpeedMps);
            Assert.Equal(5.5, Assert.Single(Parse("{ method = \"Game.Mover.Move\", scale = 4, max_speed_mps = 5.5 }")).MaxSpeedMps);
        }

        [Fact]
        public void A_scaled_step_is_capped_at_the_speed_but_never_below_the_game_own()
        {
            const float dt = 0.02f;
            Assert.Equal(4f, Runtime.FirstPersonTurn.StepFactor(1.1f * dt, 4, 5.66, dt), 4);
            Assert.Equal(4f, Runtime.FirstPersonTurn.StepFactor(1.1f * dt, 4, 0, dt), 4);
            Assert.Equal(1f, Runtime.FirstPersonTurn.StepFactor(5.66f * dt, 4, 5.66, dt), 4);
            Assert.Equal(5.66f / 1.43f, Runtime.FirstPersonTurn.StepFactor(1.43f * dt, 4, 5.66, dt), 3);
            Assert.Equal(1f, Runtime.FirstPersonTurn.StepFactor(8f * dt, 4, 5.66, dt), 4);
            Assert.Equal(4f, Runtime.FirstPersonTurn.StepFactor(0, 4, 5.66, dt), 4);
        }

        [Fact]
        public void A_scaled_hold_reads_along_push_and_its_fade_out()
        {
            const string hold = "{ method = \"Game.Mover.Move\", scale = 4, pushed_off_ahead_deg = 22.5, along_push_s = 0.15, fade_out_s = 0.25 }";
            FirstPersonHold h = Assert.Single(Parse(hold, Controls + "move = \"state.move\"\n"));
            Assert.Equal(0.15, h.AlongPushS);
            Assert.Equal(0.25, h.FadeOutS);
            FirstPersonHold plain = Assert.Single(Parse("{ method = \"Game.Mover.Move\", scale = 4 }"));
            Assert.Equal(0, plain.AlongPushS);
            Assert.Equal(0, plain.FadeOutS);
            Assert.Contains("along_push_s needs [first_person.controls] with move",
                Assert.Throws<ProfileException>(() => Parse("{ method = \"Game.Mover.Move\", scale = 4, along_push_s = 0.15 }")).Message);
        }

        private static (float x, float y, float z) Laid(float sx, float sy, float sz, float px, float py, float pz, float ux = 0, float uy = 1, float uz = 0)
        {
            Runtime.FirstPersonTurn.LayAlong(ref sx, ref sy, ref sz, px, py, pz, ux, uy, uz);
            return (sx, sy, sz);
        }

        [Fact]
        public void A_step_is_laid_along_the_push_keeping_its_length_across_up_and_its_rise()
        {
            var right = Laid(0, 0.5f, 0.1f, 1, 0, 0);
            Assert.Equal(0.1f, right.x, 5);
            Assert.Equal(0.5f, right.y, 5);
            Assert.Equal(0f, right.z, 5);
            var back = Laid(0, 0, 0.1f, 0, 0, -2);
            Assert.Equal(-0.1f, back.z, 5);
            Assert.Equal(0f, back.x, 5);
            var diag = Laid(0.03f, 0, 0.04f, 1, 0.7f, 1);
            Assert.Equal(0.05f / (float)System.Math.Sqrt(2), diag.x, 5);
            Assert.Equal(0f, diag.y, 5);
            Assert.Equal(0.05f / (float)System.Math.Sqrt(2), diag.z, 5);
            var none = Laid(0.02f, 0.01f, 0.1f, 0, 1, 0);
            Assert.Equal((0.02f, 0.01f, 0.1f), none);
            var tilted = Laid(0.1f, 0, 0.05f, 1, 1, 0.3f, 0, 0, 1);
            Assert.Equal(0.1f / (float)System.Math.Sqrt(2), tilted.x, 5);
            Assert.Equal(0.1f / (float)System.Math.Sqrt(2), tilted.y, 5);
            Assert.Equal(0.05f, tilted.z, 5);
        }

        [Fact]
        public void A_fading_scale_runs_from_the_scale_to_one_over_the_fade()
        {
            Assert.Equal(4, Runtime.FirstPersonTurn.FadedScale(4, 0, 0.25), 6);
            Assert.Equal(2.5, Runtime.FirstPersonTurn.FadedScale(4, 0.125, 0.25), 6);
            Assert.Equal(1, Runtime.FirstPersonTurn.FadedScale(4, 0.25, 0.25), 6);
            Assert.Equal(1, Runtime.FirstPersonTurn.FadedScale(4, 3, 0.25), 6);
            Assert.Equal(4, Runtime.FirstPersonTurn.FadedScale(4, -0.01, 0.25), 6);
        }

        [Fact]
        public void A_hold_for_pushes_off_straight_ahead_needs_the_controls_to_read_the_push()
        {
            const string hold = "{ field = \"Game.Mover.mode\", value = \"Strafe\", pushed_off_ahead_deg = 22.5 }";
            Assert.Equal(22.5, Assert.Single(Parse(hold, Controls + "move = \"state.move\"\n")).PushedOffAheadDeg);
            Assert.Contains("needs [first_person.controls] with move", Assert.Throws<ProfileException>(() => Parse(hold)).Message);
            Assert.Contains("needs [first_person.controls] with move", Assert.Throws<ProfileException>(() => Parse(hold, Controls)).Message);
        }

        [Theory]
        [InlineData("{ value = true }", "needs one of field or method")]
        [InlineData("{ field = \"A.b\", method = \"A.C\", value = true }", "needs one of field or method")]
        [InlineData("{ field = \"flag\", value = true }", "field must be <component type>.<member>")]
        [InlineData("{ method = \"Game..Player.Face\", value = true }", "method must be <component type>.<member>")]
        [InlineData("{ method = \"Game.Player.Face()\", value = true }", "method must be <component type>.<member>")]
        [InlineData("{ method = \"Game.Player.Face\" }", "value must be one of them")]
        [InlineData("{ method = \"Game.Player.Face\", value = \"Strafe\" }", "value must be one of them")]
        [InlineData("{ field = \"Game.Player.mode\" }", "value must be true or false, or the name")]
        [InlineData("{ field = \"Game.Player.mode\", value = 1 }", "value must be true or false, or the name")]
        [InlineData("{ field = \"Game.Player.mode\", value = \"Not A Name\" }", "value must be true or false, or the name")]
        [InlineData("{ field = \"Game.Player.mode\", value = true, unless = [\"find(\"] }", "unless")]
        [InlineData("{ field = \"Game.Player.mode\", value = true, when = \"always\" }", "unknown key 'when'")]
        [InlineData("{ field = \"Game.Player.mode\", value = true, pushed_off_ahead_deg = 180 }", "pushed_off_ahead_deg must be")]
        [InlineData("{ field = \"Game.Player.mode\", value = true, pushed_off_ahead_deg = -1 }", "pushed_off_ahead_deg must be")]
        [InlineData("{ field = \"Game.Mover.step\", scale = 4 }", "needs method, not field")]
        [InlineData("{ method = \"Game.Mover.Move\", value = true, scale = 4 }", "scale or value, not both")]
        [InlineData("{ method = \"Game.Mover.Move\", scale = 0 }", "scale must be above 0")]
        [InlineData("{ method = \"Game.Mover.Move\", scale = -2 }", "scale must be above 0")]
        [InlineData("{ method = \"Game.Mover.Move\", scale = 4, max_speed_mps = 0 }", "max_speed_mps must be above 0")]
        [InlineData("{ method = \"Game.Player.Face\", value = true, max_speed_mps = 5 }", "max_speed_mps caps a scaled step, so it needs scale")]
        [InlineData("{ method = \"Game.Player.Face\", value = true, world_while_held = [\"move\"] }", "world_while_held turns fields")]
        [InlineData("{ field = \"Game.Mover.mode\", value = \"Strafe\", world_while_held = [] }", "world_while_held must name at least one")]
        [InlineData("{ field = \"Game.Mover.mode\", value = \"Strafe\", world_while_held = [\"state.move\"] }", "as a bare field name")]
        [InlineData("{ field = \"Game.Mover.mode\", value = \"Strafe\", world_while_held = \"move\" }", "world_while_held must be an array of field names")]
        [InlineData("{ field = \"Game.Mover.mode\", value = \"Strafe\", world_while_held = [\"move\", \"move\"] }", "names a field twice")]
        [InlineData("{ method = \"Game.Player.Face\", value = true, along_push_s = 0.15 }", "along_push_s turns a scaled step, so it needs scale")]
        [InlineData("{ method = \"Game.Mover.Move\", scale = 4, along_push_s = 0 }", "along_push_s must be above 0")]
        [InlineData("{ method = \"Game.Player.Face\", value = true, fade_out_s = 0.25 }", "fade_out_s eases a scaled step back, so it needs scale")]
        [InlineData("{ method = \"Game.Mover.Move\", scale = 4, fade_out_s = 0.25 }", "so it needs pushed_off_ahead_deg")]
        [InlineData("{ method = \"Game.Mover.Move\", scale = 4, fade_out_s = 0 }", "fade_out_s must be above 0")]
        [InlineData("{ method = \"Game.Mover.Move\", scale = 4, fade_out_s = 3 }", "fade_out_s must be above 0")]
        public void A_bad_hold_fails_naming_what_is_wrong(string hold, string expected)
        {
            var e = Assert.Throws<ProfileException>(() => Parse(hold));
            Assert.Contains(expected, e.Message);
        }

        [Fact]
        public void Hold_must_be_a_list_of_tables()
        {
            Assert.Contains("list of tables", Assert.Throws<ProfileException>(() => Profile.Parse(Body + "hold = \"Game.Player.Face\"\n", "s.toml")).Message);
            Assert.Contains("list of tables", Assert.Throws<ProfileException>(() => Profile.Parse(Body + "hold = [true]\n", "l.toml")).Message);
        }

        [Fact]
        public void One_member_cannot_be_held_twice()
        {
            Assert.Contains("names Game.Player.Face twice", Assert.Throws<ProfileException>(() =>
                Parse("{ method = \"Game.Player.Face\", value = true }, { method = \"Game.Player.Face\", value = false }")).Message);
        }

        private const string OnItem = "schema = 1\n[players]\ncameras = \"find_all(Cam)\"\nindex = \"$item.Id()\"\ncount = 2\n" +
                                      "[first_person]\nbody = \"$item.Character()\"\n";

        [Fact]
        public void A_body_on_each_item_takes_a_method_answered_on_the_item()
        {
            FirstPersonHold h = Assert.Single(Profile.Parse(OnItem + "hold = [{ method = \"Cam.Fades\", value = false }]\n", "i.toml").FirstPerson.Holds);
            Assert.True(h.IsMethod);
            Assert.Equal("Fades", h.Member);
            Assert.Equal(false, h.Value);
        }

        [Theory]
        [InlineData("{ field = \"Cam.fades\", value = false }")]
        [InlineData("{ method = \"Cam.Move\", scale = 2 }")]
        [InlineData("{ method = \"Cam.Fades\", value = false, unless = [\"Cam.x\"] }")]
        public void A_body_on_each_item_takes_nothing_else(string hold)
        {
            Assert.Contains("a body on $item", Assert.Throws<ProfileException>(() => Profile.Parse(OnItem + "hold = [" + hold + "]\n", "i.toml")).Message);
        }

        // The host needs Unity and the patch needs Harmony, neither of which is here, so their source is read.
        [Fact]
        public void An_item_is_answered_only_for_the_player_whose_own_view_is_at_the_eye()
        {
            string host = Source("Host.cs"), rig = Source("Runtime/CameraRig.cs"), holds = Source("Runtime/FirstPersonItemHolds.cs");
            Assert.Contains("if (ReferenceEquals(_assignedItems[i], item)) return _players[i].Rig.AtEye;", Source("Host.Players.cs"));
            Assert.Contains("if (_profile.FirstPerson.OnItem) _itemHolds = new FirstPersonItemHolds(_profile.FirstPerson.Holds, _types, AtEyeOnItem);", host);
            Assert.Contains("_itemHolds?.Dispose();", host.Substring(host.IndexOf("void OnDestroy()", System.StringComparison.Ordinal)));
            Assert.Contains("_itemHolds?.Update();", Source("Host.Frame.cs"));
            Assert.Contains("public bool AtEye => _active && NearOrAtEye;", rig);
            Assert.Contains("private bool NearOrAtEye => _firstPersonView || (_flying && _flyingNearEye);", rig);
            Assert.Contains("if (!ByMethod.TryGetValue(__originalMethod, out bool value) || !_atEye(__instance)) return;", holds);
            Assert.Contains("_harmony.UnpatchAll(HarmonyId);", holds);
        }

        private static string Source(string file, [CallerFilePath] string here = "") =>
            File.ReadAllText(Path.Combine(Path.GetDirectoryName(here), "..", "UniversalHeadTracking.Unity", file)).Replace("\r\n", "\n");

        [Fact]
        public void Wobbly_Life_does_not_fade_the_body_out_while_the_view_is_at_the_eyes()
        {
            FirstPersonSection f = Shipped("Wobbly Life.toml").FirstPerson;
            Assert.True(f.OnItem);
            FirstPersonHold h = Assert.Single(f.Holds);
            Assert.Equal("GameplayCamera", h.Type);
            Assert.Equal("IsUsingCharacterCutoff", h.Member);
            Assert.Equal(false, h.Value);
        }

        [Fact]
        public void Holds_are_refused_where_there_is_no_one_body_to_hold_them_on()
        {
            const string hold = "hold = [{ field = \"Game.Player.mode\", value = true }]\n";
            Assert.Contains("eye = \"game\" has no body",
                Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[first_person]\neye = \"game\"\n" + hold +
                                                                    "[[module]]\nname = \"unity.vrising.camera\"\nlook_at_up_m = 1.05\n", "e.toml")).Message);
        }

        internal static Profile Shipped(string file)
        {
            string path = ShippedProfileDirs.Find("unity", file);
            Assert.True(path != null, "no shipped profile " + file);
            return Profile.Parse(File.ReadAllText(path), path);
        }

        [Theory]
        [InlineData("valheim.toml", "Player", "AlwaysRotateCamera", true)]
        [InlineData("Risk of Rain 2.toml", "RoR2.CharacterBody", "get_shouldAim", true)]
        public void The_shipped_third_person_profiles_name_the_strafe_or_aim_mode_they_hold(string file, string type, string member, bool isMethod)
        {
            Profile shipped = Shipped(file);
            FirstPersonHold h = Assert.Single(shipped.FirstPerson.Holds);
            Assert.Equal(type, h.Type);
            Assert.Equal(member, h.Member);
            Assert.Equal(isMethod, h.IsMethod);
            Assert.Equal(true, h.Value);
        }
    }
}
