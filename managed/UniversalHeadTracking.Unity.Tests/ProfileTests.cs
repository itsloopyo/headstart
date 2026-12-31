// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.IO;
using CameraUnlock.Core.Ads;
using UniversalHeadTracking.Unity.Profiles;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class ProfileTests
    {
        [Fact]
        public void GreenHellKeepsTheVrMarkBeyondTheNearFade()
        {
            Profile game = FirstPersonHoldTests.Shipped("GH.toml");
            Assert.Equal("Player.Get()", game.Aim.Skip.ToString());
            Assert.Equal(0.75f, game.Vr.ReticleDepth(0.1f, 1, 0));
            Assert.Equal(1.5f, game.Vr.ReticleDepth(0, 2, -1));
            Assert.Equal(1f, game.Vr.ReticleDepth(0.1f, 1, 0.25f));
            Assert.Equal(7f, game.Vr.ReticleDepth(7, 1, 0.25f));
            Assert.Equal(0.1f, new VrSection().ReticleDepth(0.1f, 1, 0));
            Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[vr]\nmin_reticle_m = -1", "bad.toml"));
        }

        [Fact]
        public void A_full_profile_reads_every_section()
        {
            Profile p = Profile.Parse(@"
schema = 1
[game]
name = ""Test Game""
exe = ""Test.exe""
also_exe = [""TestDX12.exe""]
engine = ""unity""
[gates]
cursor = false
scenes = [""MainMenu""]
[[gate]]
kind = ""unless_equals""
path = ""GameState.Instance.mode""
value = ""Playing""
reason = ""not playing""
[[gate]]
kind = ""view_near""
path = ""$camera.transform""
unreadable = ""pass_if_missing""
[camera]
path = ""PlayerCam.Instance.cam""
[apply]
mode = ""transform_relative""
[[follow]]
component = ""Player.Instance.flashlight""
[ads]
aiming = ""Player.Instance.aiming""
[head]
bone = ""Neck""
multiplier = 0.8
pitches_with_view = false
unless = [""Player.Instance.cutscene""]
[[scope]]
method = ""Game.Portal.Render""
view = ""tracked""
[[module]]
name = ""unity.example""
anything = 3
", "test.toml");
            Assert.Equal("Test Game", p.Name);
            Assert.Equal(new[] { "Test.exe", "TestDX12.exe" }, p.Exes.ToArray());
            Assert.False(p.CursorGate);
            Assert.Equal(new[] { "MainMenu" }, p.Scenes.ToArray());
            Assert.Equal(GateKind.UnlessEquals, p.Gates[0].Kind);
            Assert.Equal(new object[] { "Playing" }, p.Gates[0].Values.ToArray());
            Assert.Equal("not playing", p.Gates[0].Reason);
            Assert.Equal(Unreadable.PassIfMissing, p.Gates[1].Unreadable);
            Assert.Equal(ApplyMode.TransformRelative, p.Apply.Mode);
            Assert.Null(p.LightMultiplier);
            Assert.Equal("Player.Instance.aiming", p.Ads.Aiming[0].ToString());
            Assert.Equal("Neck", p.Head.Bone);
            Assert.Equal(0.8, p.Head.Multiplier);
            Assert.False(p.Head.PitchesWithView);
            Assert.Equal("Player.Instance.cutscene", p.Head.Unless[0].ToString());
            Assert.Equal("Game.Portal", p.Scopes[0].Type);
            Assert.Equal(ScopeView.Tracked, p.Scopes[0].View);
            Assert.Equal(3L, p.Modules[0].Settings["anything"]);
        }

        [Fact]
        public void Equals_gates_take_a_list_and_position_takes_limits()
        {
            Profile p = Profile.Parse(@"
schema = 1
[[gate]]
kind = ""unless_equals""
path = ""Game.view""
value = [""World"", ""WakingUp"", 3]
[position]
limit_x_m = 0.3
limit_back_m = 0
[camera]
path = ""Cams.Main.cam""
else_main = true
", "list.toml");
            Assert.Equal(new object[] { "World", "WakingUp", 3.0 }, p.Gates[0].Values.ToArray());
            Assert.Equal(0.3, p.Limits.X);
            Assert.Equal(0.0, p.Limits.Back);
            Assert.Null(p.Limits.Up);
            Assert.True(p.Camera.ElseMain);
            Assert.Null(p.WorldSpaceYaw);
            Assert.False(Profile.Parse("schema = 1\n[view]\nyaw_mode = \"camera\"", "v.toml").WorldSpaceYaw);
            Assert.True(Profile.Parse("schema = 1\n[view]\nyaw_mode = \"world\"", "v.toml").WorldSpaceYaw);
            Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[view]\nyaw_mode = \"car\"", "v.toml"));
            // The aim mode is the player's: a profile that names one is refused.
            Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[ads]\naiming = \"a.b\"\nmode = \"stock_sights\"\n", "m.toml"));
        }

        [Fact]
        public void Absent_ads_says_what_the_game_lacks_and_is_one_answer_with_ads()
        {
            Profile p = Profile.Parse("schema = 1\n[absent]\nads = \"no weapon, sights or zoom\"\n", "a.toml");
            Assert.Equal("no weapon, sights or zoom", p.AdsAbsent);
            Assert.Null(p.Ads);
            Assert.Null(Profile.Parse("schema = 1\n", "a.toml").AdsAbsent);
            Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[absent]\nads = \" \"\n", "a.toml"));
        }

        [Fact]
        public void Game_OnlineMode_IsLeftToHeadstart()
        {
            Profile.Parse("schema = 1\n[game]\nname = \"G\"\nexe = \"g.exe\"\nonline_mode = \"Versus\"\n", "g.toml");
            Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[ads]\naiming = \"a.b\"\n[absent]\nads = \"no gun\"\n", "a.toml"));
            Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[absent]\ncrosshair = \"none\"\n", "a.toml"));
        }

        [Fact]
        public void Keep_game_fov_says_why_the_games_own_field_of_view_is_kept()
        {
            Assert.Equal("shot by shot", Profile.Parse("schema = 1\n[view]\nkeep_game_fov = \"shot by shot\"\n", "a.toml").KeepGameFov);
            Assert.Null(Profile.Parse("schema = 1\n", "a.toml").KeepGameFov);
            Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[view]\nkeep_game_fov = \" \"\n", "a.toml"));
        }

        [Fact]
        public void Put_away_names_what_is_not_held_and_when()
        {
            const string gate = "schema = 1\n[[put_away]]\nkind = \"while_false\"\npath = \"Hand.held\"\n";
            PutAwaySection a = Assert.Single(Profile.Parse(gate + "under = \"Hand.item\"\n", "w.toml").PutAway);
            Assert.Equal(GateKind.WhileFalse, a.While.Kind);
            Assert.NotNull(a.Under);
            Assert.Empty(Profile.Parse("schema = 1\n", "w.toml").PutAway);
            foreach (string bad in new[] { "", "under = \"Hand.item\"\npvp = true\n", "under = \"Hand.item\"\ncutscene = true\n" })
                Assert.Throws<ProfileException>(() => Profile.Parse(gate + bad, "w.toml"));
        }

        [Fact]
        public void Weapon_names_the_cameras_that_draw_the_held_weapon()
        {
            Profile p = Profile.Parse("schema = 1\n[weapon]\ncameras = [\"Gun.Camera\", '$camera.transform.Find(\"Gun\")']\n", "w.toml");
            Assert.Equal(2, p.Weapon.Cameras.Count);
            Assert.Single(Profile.Parse("schema = 1\n[weapon]\ncameras = \"Gun.Camera\"\n", "w.toml").Weapon.Cameras);
            Assert.Null(Profile.Parse("schema = 1\n", "w.toml").Weapon);
            Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[weapon]\ncameras = []\n", "w.toml"));
            Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[weapon]\ncamera = \"Gun.Camera\"\n", "w.toml"));
            Profile pass = Profile.Parse("schema = 1\n[weapon]\npass = \"Hud.Pass.Execute\"\n", "w.toml");
            Assert.Equal("Hud.Pass.Execute", pass.Weapon.Pass);
            Assert.Empty(pass.Weapon.Cameras);
            foreach (string bad in new[] { "", "pass = \"Execute\"", "pass = \"Pass.\"", "pass = \".Execute\"", "cameras = \"Gun.Camera\"\npass = \"Pass.Execute\"" })
                Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[weapon]\n" + bad + "\n", "w.toml"));
        }

        [Fact]
        public void Stereo_says_how_far_off_the_screen_is_or_why_there_is_no_3D()
        {
            StereoSection none = Profile.Parse("schema = 1\n", "s.toml").Stereo;
            Assert.Equal(1.0, none.ScreenM);
            Assert.Null(none.Off);
            StereoSection s = Profile.Parse("schema = 1\n[stereo]\nscreen_m = 2.5\noff = \"a 2D game\"\n", "s.toml").Stereo;
            Assert.Equal(2.5, s.ScreenM);
            Assert.Equal(2.5, s.ScreenAt(false));
            Assert.Equal(1.0, s.ScreenAt(true));
            Assert.Equal(0.5, new StereoSection { ScreenM = 0.5 }.ScreenAt(true));
            Assert.Equal("a 2D game", s.Off);
            Assert.Empty(s.Without);
            MemberPath without = Assert.Single(Profile.Parse("schema = 1\n[stereo]\nwithout = [\"Game.Hud.vignette\"]\n", "s.toml").Stereo.Without);
            Assert.Equal("Game.Hud.vignette", without.ToString());
            Assert.Empty(s.HudCameras);
            MemberPath hud = Assert.Single(Profile.Parse("schema = 1\n[stereo]\nhud_cameras = [\"Game.Hud.camera\"]\n", "s.toml").Stereo.HudCameras);
            Assert.Equal("Game.Hud.camera", hud.ToString());
            Assert.Null(s.ScreenAtPath);
            Assert.Equal("Game.Tablet.screen", Profile.Parse("schema = 1\n[stereo]\nscreen_at = \"Game.Tablet.screen\"\n", "s.toml").Stereo.ScreenAtPath.ToString());
            Assert.Empty(s.SceneEffects);
            Assert.Empty(s.PerEye);
            Assert.Equal("Sky.Clouds.last", Assert.Single(Profile.Parse("schema = 1\n[stereo]\nper_eye = [\"Sky.Clouds.last\"]\n", "s.toml").Stereo.PerEye));
            Assert.Empty(s.PerEyeTextures);
            Assert.Equal("_Last", Assert.Single(Profile.Parse("schema = 1\n[stereo]\nper_eye = [\"Sky.last\"]\nper_eye_textures = [\"_Last\"]\n", "s.toml").Stereo.PerEyeTextures));
            Assert.Equal("Sky.made", Assert.Single(Profile.Parse("schema = 1\n[stereo]\nper_eye = [\"Sky.last\"]\nper_eye_restart = [\"Sky.made\"]\n", "s.toml").Stereo.PerEyeRestart));
            Assert.Equal("Gamma", Assert.Single(Profile.Parse("schema = 1\n[stereo]\nscene_effects = [\"Gamma\"]\n", "s.toml").Stereo.SceneEffects));
            foreach (string bad in new[] { "screen_m = 0", "screen_m = -1", "screen_m = \"far\"", "off = \" \"", "depth = 2", "without = 3", "hud_cameras = 3", "scene_effects = 3", "screen_at = 3", "per_eye = 3", "per_eye = [\"Clouds\"]", "per_eye = [\"Clouds.\"]", "per_eye = [\".last\"]", "per_eye_textures = 3", "per_eye_textures = [\"_Last\"]", "per_eye = [\"Sky.last\"]\nper_eye_textures = [\"Sky.last\"]", "per_eye = [\"Sky.last\"]\nper_eye_restart = [\"Sky\"]", "per_eye = [\"Sky.last\"]\nper_eye_restart = [\"Fog.made\"]" })
                Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[stereo]\n" + bad + "\n", "s.toml"));
            const string players = "schema = 1\n[players]\ncameras = \"G.cameras\"\nindex = \"G.index\"\ncount = 2\n[stereo]\n";
            Assert.Equal(2.0, Profile.Parse(players + "screen_m = 2\n", "s.toml").Stereo.ScreenM);
            foreach (string one in new[] { "scene_effects = [\"Gamma\"]", "screen_at = \"Game.Tablet.screen\"" })
                Assert.Throws<ProfileException>(() => Profile.Parse(players + one + "\n", "s.toml"));
        }

        [Fact]
        public void Vr_lists_what_is_off_in_a_headset()
        {
            Assert.Empty(Profile.Parse("schema = 1\n", "v.toml").Vr.Without);
            Profile inside = Profile.Parse("schema = 1\n[vr]\nwithout = [\"Game.Hud.scaler\"]\n", "v.toml");
            Assert.Equal("Game.Hud.scaler", Assert.Single(inside.Vr.Without).ToString());
            Assert.Empty(inside.Stereo.Without);
        }

        [Fact]
        public void Vr_lists_when_the_game_turns_the_view_itself()
        {
            Assert.Empty(Profile.Parse("schema = 1\n[vr]\nup = \"world\"\n", "v.toml").Vr.Carried);
            Assert.Equal("Game.Player.IsPiloting()", Assert.Single(Profile.Parse("schema = 1\n[vr]\ncarried = [\"Game.Player.IsPiloting()\"]\n", "v.toml").Vr.Carried).ToString());
            Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[vr]\ncarried = true\n", "v.toml"));
            Assert.Null(Profile.Parse("schema = 1\n[vr]\nup = \"world\"\n", "v.toml").Vr.Ground);
            Assert.Equal("Game.Player.GetGround()", Profile.Parse("schema = 1\n[vr]\nground = \"Game.Player.GetGround()\"\n", "v.toml").Vr.Ground.ToString());
        }

        [Fact]
        public void Vr_lists_what_says_the_player_looks_through_glass()
        {
            Assert.Empty(Profile.Parse("schema = 1\n", "v.toml").Vr.Glass);
            Assert.Empty(Profile.Parse("schema = 1\n", "v.toml").Vr.GlassFields);
            Assert.Equal("Eye.logic.meshes", Assert.Single(Profile.Parse("schema = 1\n[vr]\nglass = [\"Gun.scoped\"]\nglass_fields = [\"Eye.logic.meshes\"]\n", "v.toml").Vr.GlassFields));
            foreach (string bad in new[] { "glass_fields = [\"Eye.meshes\"]", "glass = [\"Gun.scoped\"]\nglass_fields = 3", "glass = [\"Gun.scoped\"]\nglass_fields = [\"Eye\"]", "glass = [\"Gun.scoped\"]\nglass_fields = [\"Eye.\"]", "glass = [\"Gun.scoped\"]\nglass_fields = [\"Sky.last\"]\n[stereo]\nper_eye = [\"Sky.last\"]" })
                Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[vr]\n" + bad + "\n", "v.toml"));
            Profile scoped = Profile.Parse("schema = 1\n[vr]\nglass = [\"Game.Gun.scoped\", \"Game.Player.aims\"]\n", "v.toml");
            Assert.Equal(new[] { "Game.Gun.scoped", "Game.Player.aims" }, scoped.Vr.Glass.ConvertAll(p => p.ToString()));
            Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[vr]\nglass = 3\n", "v.toml"));
        }

        [Fact]
        public void Vr_lists_what_of_the_HUD_stands_lower_while_the_glass_is_up()
        {
            const string Scoped = "schema = 1\n[vr]\nglass = [\"Gun.scoped\"]\n";
            string Under(string part) => "under_glass = [{ " + part + " }]\n";
            UnderGlassSection line = Assert.Single(Profile.Parse(Scoped + Under("path = \"Hud.line\", top = 0.28"), "v.toml").Vr.UnderGlass);
            Assert.Equal(("Hud.line", 0.28), (line.Path.ToString(), line.Top));
            foreach (string bad in new[] { Scoped + Under("path = \"Hud.line\""), Scoped + Under("path = \"Hud.line\", top = 1.5"), Scoped + Under("path = \"Hud.line\", top = -0.1"), Scoped + Under("top = 0.1"), Scoped + Under("path = \"Hud.line\", top = 0.1, up = 1"), "schema = 1\n[vr]\n" + Under("path = \"Hud.line\", top = 0.1") })
                Assert.Throws<ProfileException>(() => Profile.Parse(bad, "v.toml"));
        }

        [Fact]
        public void Vr_says_how_many_units_a_metre_is()
        {
            VrSection none = Profile.Parse("schema = 1\n", "v.toml").Vr;
            Assert.Equal(1.0, none.Scale);
            Assert.Null(none.ScalePath);
            Assert.Equal(100.0, Profile.Parse("schema = 1\n[vr]\nscale = 100\n", "v.toml").Vr.Scale);
            Assert.Equal("Game.Player.size", Profile.Parse("schema = 1\n[vr]\nscale = \"Game.Player.size\"\n", "v.toml").Vr.ScalePath.ToString());
            foreach (string bad in new[] { "scale = 0", "scale = -1", "scale = true", "units = 2" })
                Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[vr]\n" + bad + "\n", "v.toml"));
        }

        [Fact]
        public void Vr_says_how_far_the_eyes_are_from_the_games_camera()
        {
            VrSection Of(string line) => Profile.Parse("schema = 1\n[vr]\n" + line + "\n", "v.toml").Vr;
            Assert.Equal(new[] { 0.0, 0.0, 0.0 }, Of("scale = 1").EyeOffsetM);
            Assert.Equal(new[] { 0.0, 0.15, 1.0 }, Of("eye_offset_m = [0.0, 0.15, 1]").EyeOffsetM);
            foreach (string bad in new[] { "eye_offset_m = 0.15", "eye_offset_m = [0.1, 0.2]", "eye_offset_m = [0, \"up\", 0]" })
                Assert.Throws<ProfileException>(() => Of(bad));
        }

        [Fact]
        public void Vr_says_how_near_the_eyes_see()
        {
            VrSection Of(string line) => Profile.Parse("schema = 1\n[vr]\n" + line + "\n", "v.toml").Vr;
            Assert.Equal(0.0, Of("scale = 1").NearClipM);
            Assert.Equal(0.05, Of("near_clip_m = 0.05").NearClipM);
            Assert.Throws<ProfileException>(() => Of("near_clip_m = 0"));
        }

        [Fact]
        public void Vr_says_whether_an_eye_looks_at_the_middle_of_its_picture()
        {
            VrSection Of(string line) => Profile.Parse("schema = 1\n[vr]\n" + line + "\n", "v.toml").Vr;
            Assert.False(Of("scale = 1").Centred);
            Assert.True(Of("centred = true").Centred);
            Assert.Throws<ProfileException>(() => Of("centred = 1"));
        }

        [Fact]
        public void Vr_says_whether_meshes_keep_their_detail_as_far_as_on_a_flat_screen()
        {
            VrSection Of(string line) => Profile.Parse("schema = 1\n[vr]\n" + line + "\n", "v.toml").Vr;
            Assert.False(Of("scale = 1").FlatDetail);
            Assert.True(Of("flat_detail = true").FlatDetail);
            Assert.Throws<ProfileException>(() => Of("flat_detail = 1"));
        }

        [Fact]
        public void Vr_says_which_way_is_up()
        {
            VrSection Of(string line) => Profile.Parse("schema = 1\n[vr]\n" + line + "\n", "v.toml").Vr;
            Assert.Equal(VrUp.World, Of("scale = 1").Up);
            Assert.False(Of("scale = 1").UpGiven);
            Assert.Equal(VrUp.World, Of("up = \"world\"").Up);
            Assert.True(Of("up = \"world\"").UpGiven);
            Assert.Equal(VrUp.Camera, Of("up = \"camera\"").Up);
            Assert.Null(Of("up = \"camera\"").UpPath);
            Assert.Equal(VrUp.Path, Of("up = \"Game.Player.transform.up\"").Up);
            Assert.Equal("Game.Player.transform.up", Of("up = \"Game.Player.transform.up\"").UpPath.ToString());
            Assert.Throws<ProfileException>(() => Of("up = 1"));
        }

        [Theory]
        [InlineData("", false, false)]
        [InlineData("", true, true)]
        [InlineData("up = \"world\"", true, false)]
        [InlineData("up = \"camera\"", false, true)]
        [InlineData("up = \"Game.Player.transform.up\"", true, false)]
        public void The_way_that_is_up_is_the_profiles_and_then_what_the_head_turns_about(string given, bool cameraYaw, bool cameras)
        {
            Assert.Equal(cameras, Profile.Parse("schema = 1\n[vr]\n" + given + "\n", "v.toml").Vr.UpIsCameras(cameraYaw));
        }

        [Fact]
        public void A_game_with_no_one_way_up_says_which_it_is_in_a_headset()
        {
            const string yaw = "schema = 1\n[view]\nyaw_mode = \"camera\"\n";
            Assert.Contains("[vr] up", Profile.Parse(yaw, "v.toml").NoInside);
            Assert.Null(Profile.Parse(yaw + "[vr]\nup = \"camera\"\n", "v.toml").NoInside);
            Assert.Null(Profile.Parse("schema = 1\n", "v.toml").NoInside);
        }

        [Fact]
        public void A_scope_can_be_skipped_for_the_eyes()
        {
            Assert.Equal(ScopeView.AfterEyes, Profile.Parse("schema = 1\n[[scope]]\nmethod = \"Game.Sea.OnPostRender\"\nview = \"after_eyes\"\n", "s.toml").Scopes[0].View);
            Assert.Equal(ScopeView.Skipped, Profile.Parse("schema = 1\n[[scope]]\nmethod = \"Game.Scaler.OnPreRender\"\nview = \"skipped\"\n", "s.toml").Scopes[0].View);
            Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[[scope]]\nmethod = \"Game.Scaler.OnPreRender\"\nview = \"skipped\"\neach_eye = true\n", "s.toml"));
        }

        [Fact]
        public void A_scope_can_run_for_each_eye()
        {
            Scope Of(string view, string more) => Assert.Single(Profile.Parse("schema = 1\n[[scope]]\nmethod = \"Portals.LateUpdate\"\nview = \"" + view + "\"\n" + more, "s.toml").Scopes);
            Assert.False(Of("tracked", "").EachEye);
            Assert.True(Of("tracked", "each_eye = true").EachEye);
            Assert.True(Of("drawn", "each_eye = true").EachEye);
            // The game's own view is the same for both eyes.
            Assert.Throws<ProfileException>(() => Of("clean", "each_eye = true"));
            Assert.Throws<ProfileException>(() => Of("tracked", "each_eye = 1"));
            Assert.False(Of("tracked", "each_eye = true").FillsView);
            Assert.True(Of("tracked", "each_eye = true\nfills_view = true").FillsView);
            Assert.Throws<ProfileException>(() => Of("tracked", "fills_view = true"));
            Assert.False(Of("tracked", "").OnHud);
            Assert.True(Of("tracked", "on_hud = true").OnHud);
            Assert.True(Of("drawn", "on_hud = true").OnHud);
            Assert.True(Of("clean", "on_hud = true").OnHud);
            Assert.Throws<ProfileException>(() => Of("tracked", "each_eye = true\non_hud = true"));
        }

        [Fact]
        public void Widescreen_names_the_games_own_bars()
        {
            Profile p = Profile.Parse("schema = 1\n[widescreen]\nbars = \"find(LetterboxCameraBars).GetComponent(typeof(UnityEngine.Canvas))\"\n", "w.toml");
            Assert.Single(p.Widescreen.Bars);
            Assert.Equal("find(LetterboxCameraBars).GetComponent(typeof(UnityEngine.Canvas))", p.Widescreen.Bars[0].ToString());
            Assert.Equal(2, Profile.Parse("schema = 1\n[widescreen]\nbars = [\"Bars.Active.left\", \"Bars.Active.right\"]\n", "w.toml").Widescreen.Bars.Count);
            Assert.Null(Profile.Parse("schema = 1\n", "w.toml").Widescreen);
            Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[widescreen]\n", "w.toml"));
            Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[widescreen]\nbars = []\n", "w.toml"));
            Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[widescreen]\nbars = 3\n", "w.toml"));
            Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[widescreen]\nbars = \"Bars.Active\"\nfill = true\n", "w.toml"));
            Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[wide_screen]\nbars = \"Bars.Active\"\n", "w.toml"));
        }

        [Fact]
        public void Scales_hold_and_players_read()
        {
            Profile p = Profile.Parse(@"
schema = 1
[[scale]]
kind = ""while_true""
path = ""PlayerState.InConversation()""
factor = 0.15
[apply]
mode = ""view_matrix""
hold = ""frame""
[players]
cameras = ""find_all(GameplayCamera)""
index = ""$item.GetLocalPlayerid()""
count = 4
", "s.toml");
            Assert.Equal(0.15, p.Scales[0].Factor);
            Assert.Equal(GateKind.WhileTrue, p.Scales[0].When.Kind);
            Assert.True(p.Apply.HoldFrame);
            Assert.Equal(4, p.Players.Count);
            Assert.Equal("$item.GetLocalPlayerid()", p.Players.Index.ToString());
            Assert.False(Profile.Parse("schema = 1", "e.toml").Apply.HoldFrame);
            Assert.False(Profile.Parse("schema = 1", "e.toml").Apply.HoldTick);
            Assert.True(Profile.Parse("schema = 1\n[apply]\nmode = \"transform\"\nhold = \"tick\"", "t.toml").Apply.HoldTick);
            Assert.False(Profile.Parse("schema = 1", "e.toml").Apply.PoseFirst);
            Assert.True(Profile.Parse("schema = 1\n[apply]\nmode = \"transform_relative\"\npose_first = true", "f.toml").Apply.PoseFirst);
            Assert.Empty(Profile.Parse("schema = 1", "e.toml").Scales);
        }

        [Fact]
        public void Players_read_a_camera_a_first_index_and_a_crosshair_on_each_item()
        {
            Profile p = Profile.Parse(@"
schema = 1
[players]
cameras = ""find_all(PlayerGameScreen)""
camera = ""$item.Player.Camera""
index = ""$item.Player.playerNumber""
first = 1
reticle = ""$item.crosshairSprite.transform.parent""
count = 8
", "p.toml");
            Assert.Equal("$item.Player.Camera", Assert.Single(p.Players.Camera).ToString());
            Assert.Equal(1, p.Players.First);
            Assert.Equal("$item.crosshairSprite.transform.parent", p.Players.Reticle.ToString());
            PlayersSection plain = Profile.Parse("schema = 1\n[players]\ncameras = \"find_all(A)\"\nindex = \"$item.i\"\ncount = 2", "q.toml").Players;
            Assert.Empty(plain.Camera);
            Assert.Null(plain.Reticle);
            Assert.Equal(0, plain.First);
        }

        [Theory]
        [InlineData("schema = 1\n[players]\ncameras = \"find_all(A)\"\nindex = \"$item.i\"\ncount = 2\nfirst = 2", "first must be 0 or 1")]
        [InlineData("schema = 1\n[players]\ncameras = \"find_all(A)\"\nindex = \"$item.i\"\ncount = 2\ncamera = []", "camera is an empty list")]
        [InlineData("schema = 1\n[players]\ncameras = \"find_all(A)\"\nindex = \"$item.i\"\ncount = 2\nreticle = \"$item.r\"\n[aim]\nskip = \"P.me\"", "player one's state")]
        [InlineData("schema = 1\n[[scale]]\nkind = \"while_true\"\npath = \"a.b\"", "needs a factor")]
        [InlineData("schema = 1\n[[scale]]\nkind = \"while_true\"\npath = \"a.b\"\nfactor = 1", "below 1")]
        [InlineData("schema = 1\n[[scale]]\nkind = \"while_true\"\npath = \"a.b\"\nfactor = 0.5\nfactr = 2", "factr")]
        [InlineData("schema = 1\n[apply]\nhold = \"frame\"", "needs mode = \"view_matrix\"")]
        [InlineData("schema = 1\n[apply]\nmode = \"view_matrix\"\nhold = \"always\"", "render, frame or tick")]
        [InlineData("schema = 1\n[apply]\nmode = \"view_matrix\"\nhold = \"tick\"", "needs mode = \"transform\"")]
        [InlineData("schema = 1\n[players]\ncameras = \"find_all(A)\"\nindex = \"$item.i\"\ncount = 1", "2 to 8")]
        [InlineData("schema = 1\n[players]\ncameras = \"find_all(A)\"\ncount = 2", "needs cameras and index")]
        [InlineData("schema = 1\n[camera]\npath = \"a.b\"\n[players]\ncameras = \"find_all(A)\"\nindex = \"$item.i\"\ncount = 2", "must not be set")]
        public void Scale_hold_and_player_mistakes_throw(string text, string expected)
        {
            ProfileException e = Assert.Throws<ProfileException>(() => Profile.Parse(text, "bad.toml"));
            Assert.Contains(expected, e.Message);
        }

        private const string PvpGates =
            "[[gate]]\nkind = \"while_true\"\npath = \"Net.Instance.versus\"\nreason = \"versus\"\npvp = true\n" +
            "[[gate]]\nkind = \"while_true\"\npath = \"Menu.Instance.open\"\n";

        [Fact]
        public void An_empty_anticheat_list_takes_the_pvp_gates_out()
        {
            Profile p = Profile.Parse("schema = 1\n[game]\nanticheat = []\n" + PvpGates, "t.toml");
            Assert.NotNull(p.AntiCheat);
            Assert.Empty(p.AntiCheat);
            Assert.False(p.PvpGatesHold);
            Assert.Equal(1, p.PvpGatesLifted);
            Assert.Single(p.Gates);
            Assert.False(p.Gates[0].Pvp);
        }

        [Fact]
        public void A_pre_release_profile_says_what_is_still_wrong()
        {
            Profile.Parse("schema = 1\n[game]\nprerelease = \"the gun swings\"\n", "t.toml");
            foreach (string blank in new[] { "", "  " })
            {
                ProfileException e = Assert.Throws<ProfileException>(() =>
                    Profile.Parse("schema = 1\n[game]\nprerelease = \"" + blank + "\"\n", "t.toml"));
                Assert.Contains("[game] prerelease must say", e.Message);
            }
        }

        [Fact]
        public void A_pvp_gate_is_never_marked_cutscene()
        {
            ProfileException e = Assert.Throws<ProfileException>(() => Profile.Parse(
                "schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"Net.Instance.versus\"\nreason = \"versus\"\npvp = true\ncutscene = true\n",
                "t.toml"));
            Assert.Contains("is not marked cutscene too", e.Message);
        }

        [Fact]
        public void A_gate_holds_in_a_headset_too_unless_it_says_flat_only()
        {
            const string gate = "schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"Scope.Instance.zoomed\"\n";
            Assert.False(Profile.Parse(gate, "t.toml").Gates[0].FlatOnly);
            Assert.True(Profile.Parse(gate + "flat_only = true\n", "t.toml").Gates[0].FlatOnly);
            ProfileException e = Assert.Throws<ProfileException>(() => Profile.Parse(gate + "flat_only = true\npvp = true\n", "t.toml"));
            Assert.Contains("so it is not marked flat_only too", e.Message);
            e = Assert.Throws<ProfileException>(() => Profile.Parse(
                gate + "flat_only = true\n[players]\ncameras = \"Character.ActiveCharacters\"\nindex = \"$item.LocalGameId\"\ncount = 2\n", "t.toml"));
            Assert.Contains("flat_only is not for a game with [players]", e.Message);
        }

        [Fact]
        public void A_conversation_gate_is_a_cutscene_gate()
        {
            Profile p = Profile.Parse(
                "schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"Talk.Instance.on\"\ncutscene = true\nconversation = true\n", "t.toml");
            Assert.True(p.Gates[0].Cutscene && p.Gates[0].Conversation);
            ProfileException e = Assert.Throws<ProfileException>(() => Profile.Parse(
                "schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"Talk.Instance.on\"\nconversation = true\n", "t.toml"));
            Assert.Contains("so it is marked cutscene too", e.Message);
        }

        [Fact]
        public void A_culling_declaration_is_read_by_its_form()
        {
            Profile.Parse("schema = 1\n[game]\nculling = \"unproven: nobody has looked\"\n", "t.toml");
            Profile.Parse("schema = 1\n[game]\nculling = \"proven: run x: head yaw +-60, Pitch +45\"\n", "t.toml");
            Profile.Parse("schema = 1\n[game]\nculling = \"backend: managed/X.cs: poses first\"\n", "t.toml");
            foreach (string bad in new[] { "unproven:", "proven: looked fine", "proven: yaw 60", "proven: yaw 30, pitch 20", "fine", "backend: x.cs", "backend: a b.cs: how", "none: x" })
            {
                ProfileException e = Assert.Throws<ProfileException>(() =>
                    Profile.Parse("schema = 1\n[game]\nculling = \"" + bad + "\"\n", "t.toml"));
                Assert.Contains("[game] culling must be", e.Message);
            }
        }

        [Fact]
        public void A_weapon_declaration_is_read_by_its_form()
        {
            Profile.Parse("schema = 1\n[game]\nweapon = \"none: a walking game with no weapon\"\n", "t.toml");
            Profile.Parse("schema = 1\n[game]\nweapon = \"world: run x: the gun moved with the wall\"\n", "t.toml");
            Profile.Parse("schema = 1\n[game]\nweapon = \"backend: managed/X.cs: turns it\"\n", "t.toml");
            foreach (string bad in new[] { "none:", "world: ", "drifts", "backend: x.cs", "backend: a b.cs: how" })
            {
                ProfileException e = Assert.Throws<ProfileException>(() =>
                    Profile.Parse("schema = 1\n[game]\nweapon = \"" + bad + "\"\n", "t.toml"));
                Assert.Contains("[game] weapon must be", e.Message);
            }
        }

        [Fact]
        public void A_crosshair_declaration_is_read_by_its_form()
        {
            Profile.Parse("schema = 1\n[game]\ncrosshair = \"none: a racing game has no crosshair\"\n", "t.toml");
            Profile.Parse("schema = 1\n[game]\ncrosshair = \"backend: managed/X.cs: moves it\"\n", "t.toml");
            foreach (string bad in new[] { "none:", "centre", "backend: x.cs", "backend: a b.cs: how" })
            {
                ProfileException e = Assert.Throws<ProfileException>(() =>
                    Profile.Parse("schema = 1\n[game]\ncrosshair = \"" + bad + "\"\n", "t.toml"));
                Assert.Contains("[game] crosshair must be", e.Message);
            }
        }

        [Fact]
        public void Pvp_gates_hold_without_the_key_or_with_anticheat_named()
        {
            Profile missing = Profile.Parse("schema = 1\n[game]\nname = \"G\"\n" + PvpGates, "t.toml");
            Assert.Null(missing.AntiCheat);
            Assert.True(missing.PvpGatesHold);
            Assert.Equal(2, missing.Gates.Count);
            Assert.True(missing.Gates[0].Pvp);
            Profile vac = Profile.Parse("schema = 1\n[game]\nanticheat = [\"vac\", \"other\"]\n" + PvpGates, "t.toml");
            Assert.Equal(new[] { "vac", "other" }, vac.AntiCheat.ToArray());
            Assert.Equal(2, vac.Gates.Count);
            Assert.Equal(0, vac.PvpGatesLifted);
            foreach (string name in Profile.AntiCheats)
                Assert.Single(Profile.Parse("schema = 1\n[game]\nanticheat = [\"" + name + "\"]", "t.toml").AntiCheat);
        }

        [Theory]
        [InlineData("schema = 1\n[game]\nanticheat = [\"warden\"]", "is not one of")]
        [InlineData("schema = 1\n[game]\nanticheat = [\"VAC\"]", "is not one of")]
        [InlineData("schema = 1\n[game]\nanticheat = [\"vac\", \"vac\"]", "twice")]
        [InlineData("schema = 1\n[game]\nanticheat = \"vac\"", "anticheat must be")]
        [InlineData("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"a.b\"\npvp = 1", "pvp must be")]
        [InlineData("schema = 1\n[[scale]]\nkind = \"while_true\"\npath = \"a.b\"\nfactor = 0.5\npvp = true", "pvp")]
        [InlineData("schema = 1\n[[camera_yaw]]\nkind = \"while_true\"\npath = \"a.b\"\npvp = true", "pvp and cutscene mark what holds the pose")]
        [InlineData("schema = 1\n[[camera_yaw]]\nkind = \"while_true\"\npath = \"a.b\"\ncutscene = true", "pvp and cutscene mark what holds the pose")]
        [InlineData("schema = 1\n[[camera_yaw]]\nkind = \"while_true\"\npath = \"$item.b\"", "$item")]
        [InlineData("schema = 1\n[[camera_yaw]]\nkind = \"while_true\"\npath = \"a.b\"\nunless = [\"$item.c\"]", "$item")]
        public void Anticheat_and_pvp_mistakes_throw(string text, string expected)
        {
            ProfileException e = Assert.Throws<ProfileException>(() => Profile.Parse(text, "bad.toml"));
            Assert.Contains(expected, e.Message);
        }

        [Fact]
        public void Camera_yaw_reads_its_gates()
        {
            Profile p = Profile.Parse("schema = 1\n[[camera_yaw]]\nkind = \"while_true\"\npath = \"Scanner.active\"\nreason = \"scanning\"\npvp = false\ncutscene = false", "y.toml");
            Assert.Single(p.CameraYaw);
            Assert.Equal("scanning", p.CameraYaw[0].Reason);
        }

        [Fact]
        public void Defaults_hold_every_global_feature_on()
        {
            Profile p = Profile.Parse("schema = 1", "empty.toml");
            Assert.True(p.CursorGate);
            Assert.True(p.PausedGate);
            Assert.True(p.Collision.Enabled);
            Assert.True(p.Zoom.Enabled);
            Assert.True(p.Head.Enabled);
            Assert.True(p.Head.PitchesWithView);
            Assert.Equal("Head", p.Head.Bone);
            Assert.True(p.PositionOnHorizon);
            Assert.Null(p.Apply.Mode);
        }

        [Fact]
        public void First_person_reads_its_body_bone_and_eye()
        {
            Profile p = Profile.Parse(@"
schema = 1
[first_person]
body = ""Player.Instance""
eye_offset_m = [0, 0.12, 0.08]
fov = 80
start_on = false
[hotkeys]
first_person = ""V""
", "fp.toml");
            Assert.Equal("Player.Instance", p.FirstPerson.Body.ToString());
            Assert.Equal("Head", p.FirstPerson.Bone);
            Assert.Equal(new[] { 0, 0.12, 0.08 }, p.FirstPerson.EyeOffsetM);
            Assert.Equal(80, p.FirstPerson.Fov);
            Assert.Equal(0.05, p.FirstPerson.NearClipM);
            Assert.Equal(0, p.FirstPerson.FarClipM);
            Assert.False(p.FirstPerson.StartOn);
            Assert.Equal("V", p.Hotkeys.FirstPerson);

            Profile q = Profile.Parse("schema = 1\n[first_person]\nbody = \"$camera_root\"\nbone = \"$camera_root.transform\"", "fp2.toml");
            Assert.Null(q.FirstPerson.Bone);
            Assert.NotNull(q.FirstPerson.BonePath);
            Assert.Equal(400, Profile.Parse("schema = 1\n[first_person]\nbody = \"a.b\"\nfar_clip_m = 400", "fp3.toml").FirstPerson.FarClipM);
            Assert.Null(Profile.Parse("schema = 1", "none.toml").FirstPerson);
            Assert.False(q.FirstPerson.GameEye);

            Profile g = Profile.Parse("schema = 1\n[first_person]\neye = \"game\"\n[[module]]\nname = \"unity.vrising.camera\"\nlook_at_up_m = 1.05",
                "game.toml");
            Assert.True(g.FirstPerson.GameEye);
            Assert.Null(g.FirstPerson.Body);

            Profile c = Profile.Parse("schema = 1\n[first_person]\nbody = \"a.b\"\nbone_child = \"Bip001 Head\"", "child.toml");
            Assert.Equal("Bip001 Head", c.FirstPerson.BoneChild);
            Assert.Null(c.FirstPerson.Bone);
            Assert.Null(c.FirstPerson.BonePath);
            Assert.True(c.FirstPerson.ShrinkHead);
            Assert.False(g.FirstPerson.ShrinkHead);

            Profile k = Profile.Parse("schema = 1\n[first_person]\nbody = \"a.b\"\nshrink_head = false", "keep.toml");
            Assert.False(k.FirstPerson.ShrinkHead);
            Assert.False(k.FirstPerson.OnItem);
            Assert.Equal(FirstPersonFacing.Body, k.FirstPerson.Facing);
            Assert.Equal(0, k.FirstPerson.SmoothingS);
            Assert.Null(k.FirstPerson.Upright);
        }

        private const string TwoPlayers = "[players]\ncameras = \"find_all(Cam)\"\nindex = \"$item.Id()\"\ncount = 2\n";

        [Fact]
        public void First_person_reads_each_players_body_on_its_item()
        {
            Profile p = Profile.Parse("schema = 1\n" + TwoPlayers +
                "[first_person]\nbody = \"$item.Owner().Character()\"\nbone_child = \"Head\"\nfacing = \"camera\"\n" +
                "smoothing_s = 0.04\nupright = \"$item.Owner().Character().Standing()\"\nlimp_smoothing_s = 0.2\nlimp_hides_body = true", "each.toml");
            Assert.True(p.FirstPerson.OnItem);
            Assert.Equal(FirstPersonFacing.Camera, p.FirstPerson.Facing);
            Assert.Equal(0.04, p.FirstPerson.SmoothingS);
            Assert.Equal("$item.Owner().Character().Standing()", p.FirstPerson.Upright.ToString());
            Assert.Equal(0.2, p.FirstPerson.LimpSmoothingS);
            Assert.True(p.FirstPerson.LimpHidesBody);
        }

        // Zeepkist's look-back key dropped first person for 1.5 s each way while the camera "settled".
        [Fact]
        public void Another_camera_of_the_same_item_leaves_the_view_at_the_eye()
        {
            object car = new object();
            Assert.True(FirstPersonTurn.KeepsEye(true, true, true, car, car));
            Assert.False(FirstPersonTurn.KeepsEye(true, true, true, car, new object()));
            Assert.False(FirstPersonTurn.KeepsEye(true, true, true, null, null));
            Assert.False(FirstPersonTurn.KeepsEye(true, true, false, car, car));
            Assert.False(FirstPersonTurn.KeepsEye(false, true, true, car, car));
            Assert.False(FirstPersonTurn.KeepsEye(true, false, true, car, car));
        }

        [Fact]
        public void First_person_reads_the_games_look_back_key()
        {
            Assert.Equal("a.LookingBack", Profile.Parse("schema = 1\n[first_person]\nbody = \"a.b\"\nlook_behind = \"a.LookingBack\"", "back.toml").FirstPerson.LookBehind.ToString());
            Assert.Equal("$item.back", Profile.Parse("schema = 1\n" + TwoPlayers + "[first_person]\nbody = \"$item.c\"\nlook_behind = \"$item.back\"", "backs.toml").FirstPerson.LookBehind.ToString());
            Assert.Null(Profile.Parse("schema = 1\n[first_person]\nbody = \"a.b\"", "ahead.toml").FirstPerson.LookBehind);
        }

        [Fact]
        public void A_gate_on_item_is_read_per_player()
        {
            Profile p = Profile.Parse("schema = 1\n" + TwoPlayers +
                "[[gate]]\nkind = \"while_true\"\npath = \"$item.InCutscene()\"\n[[gate]]\nkind = \"while_true\"\npath = \"Menu.open\"", "gates.toml");
            Assert.True(p.Gates[0].PerPlayer);
            Assert.False(p.Gates[1].PerPlayer);
        }

        [Theory]
        [InlineData("schema = 1\n[first_person]\nbody = \"$item.Character()\"", "needs [players]")]
        [InlineData("schema = 1\n[first_person]\nbody = \"a.b\"\nbone = \"$item.head\"", "only when body does")]
        [InlineData("schema = 1\n[first_person]\nbody = \"a.b\"\nupright = \"$item.up\"\nlimp_smoothing_s = 0.1", "only when body does")]
        [InlineData("schema = 1\n[first_person]\nbody = \"a.b\"\nlook_behind = \"$item.back\"", "only when body does")]
        [InlineData("schema = 1\n[first_person]\neye = \"game\"\nlook_behind = \"a.back\"\n[[module]]\nname = \"unity.vrising.camera\"", "look_behind is not read")]
        [InlineData("schema = 1\n[first_person]\nbody = \"a.b\"\nfacing = \"mouse\"", "facing must be")]
        [InlineData("schema = 1\n[first_person]\nbody = \"a.b\"\nsmoothing_s = 2", "smoothing_s must be 0 to 1")]
        [InlineData("schema = 1\n[first_person]\nbody = \"a.b\"\nupright = \"a.up\"", "given together")]
        [InlineData("schema = 1\n[first_person]\nbody = \"a.b\"\nlimp_smoothing_s = 0.1", "given together")]
        [InlineData("schema = 1\n[first_person]\nbody = \"a.b\"\nupright = \"a.up\"\nlimp_smoothing_s = 0.1\nlimp_hides_body = true", "limp_hides_body needs")]
        [InlineData("schema = 1\n" + TwoPlayers + "[first_person]\nbody = \"$item.c\"\nlimp_hides_body = true", "limp_hides_body needs")]
        [InlineData("schema = 1\n" + TwoPlayers + "[first_person]\nbody = \"$item.c\"\nshrink_head = false\nupright = \"$item.up\"\nlimp_smoothing_s = 0.1\nlimp_hides_body = true", "limp_hides_body needs")]
        [InlineData("schema = 1\n[players]\ncameras = \"find_all(Cam)\"\nindex = \"$item.Id()\"\ncount = 5\n[first_person]\nbody = \"$item.c\"", "flights for 4 players")]
        [InlineData("schema = 1\n" + TwoPlayers + "[camera]\nmirror = [\"find(Other).cam\"]\n[first_person]\nbody = \"$item.c\"", "mirror cameras are not")]
        [InlineData("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"$item.dead\"", "needs [players]")]
        [InlineData("schema = 1\n" + TwoPlayers + "[[gate]]\nkind = \"view_near\"\npath = \"$item.target\"", "view_near")]
        [InlineData("schema = 1\n" + TwoPlayers + "[[gate]]\nkind = \"while_true\"\npath = \"a.b\"\nunless = [\"$item.c\"]", "only a gate whose path starts at $item")]
        [InlineData("schema = 1\n" + TwoPlayers + "[[scale]]\nkind = \"while_true\"\npath = \"$item.c\"\nfactor = 0", "cannot read a [players] item")]
        public void Per_player_mistakes_throw(string text, string expected)
        {
            ProfileException e = Assert.Throws<ProfileException>(() => Profile.Parse(text, "bad.toml"));
            Assert.Contains(expected, e.Message);
        }

        [Fact]
        public void Camera_takes_several_paths_and_mirrors_in_their_own_space()
        {
            Profile one = Profile.Parse("schema = 1\n[camera]\npath = \"Cams.main\"", "one.toml");
            Assert.Equal(new[] { "Cams.main" }, one.Camera.Path.ConvertAll(m => m.ToString()).ToArray());
            Assert.Empty(Profile.Parse("schema = 1", "none.toml").Camera.Path);
            Profile p = Profile.Parse(@"schema = 1
[camera]
path = [""Inside.Instance"", ""Flight.fetch.mainCamera""]
mirror = [""Flight.fetch.cameras""]
mirror_local = [""Flight.fetch.cameras"", ""Inside.Instance""]
mirror_turn = [""Scaled.Instance.cam"", ""Scaled.Instance.galaxyCamera""]
", "spaces.toml");
            Assert.Equal(new[] { "Inside.Instance", "Flight.fetch.mainCamera" }, p.Camera.Path.ConvertAll(m => m.ToString()).ToArray());
            Assert.Single(p.Camera.Mirror);
            Assert.Equal(new[] { "Flight.fetch.cameras", "Inside.Instance" }, p.Camera.MirrorLocal.ConvertAll(m => m.ToString()).ToArray());
            Assert.Equal(new[] { "Scaled.Instance.cam", "Scaled.Instance.galaxyCamera" }, p.Camera.MirrorTurn.ConvertAll(m => m.ToString()).ToArray());
            Assert.NotNull(Profile.Parse("schema = 1\n[camera]\nmirror_turn = [\"a.b\"]\n[apply]\nmode = \"transform\"", "t.toml"));
        }

        [Theory]
        [InlineData("schema = 1\n[camera]\npath = []", "empty list")]
        [InlineData("schema = 1\n[camera]\npath = []\nelse_main = true", "empty list")]
        [InlineData("schema = 1\n[camera]\nelse_main = true", "needs a path")]
        [InlineData("schema = 1\n[camera]\nmirror_local = [\"a.b\"]\n[apply]\nmode = \"transform_relative\"", "transform_relative")]
        [InlineData("schema = 1\n[camera]\nmirror_turn = [\"a.b\"]\n[apply]\nmode = \"transform_relative\"", "transform_relative")]
        [InlineData("schema = 1\n" + TwoPlayers + "[camera]\nmirror_turn = [\"find(Other).cam\"]\n[first_person]\nbody = \"$item.c\"", "mirror cameras are not")]
        [InlineData("schema = 1\n" + TwoPlayers + "[camera]\npath = [\"a.b\", \"c.d\"]", "path must not be set")]
        public void Camera_mistakes_throw(string text, string expected)
        {
            ProfileException e = Assert.Throws<ProfileException>(() => Profile.Parse(text, "bad.toml"));
            Assert.Contains(expected, e.Message);
        }

        [Fact]
        public void An_eye_scope_runs_a_method_from_the_first_person_eye()
        {
            Profile p = Profile.Parse("schema = 1\n[first_person]\nbody = \"a.b\"\n[[scope]]\nmethod = \"Player.FindHoverObject\"\nview = \"eye\"\nfrom = \"Player.m_localPlayer.m_eye\"", "eye.toml");
            Assert.Equal("Player", p.Scopes[0].Type);
            Assert.Equal("FindHoverObject", p.Scopes[0].Method);
            Assert.Equal(ScopeView.Eye, p.Scopes[0].View);
            Assert.Equal("Player.m_localPlayer.m_eye", p.Scopes[0].From.ToString());
        }

        [Fact]
        public void A_drawn_scope_runs_a_method_with_the_camera_as_drawn()
        {
            Profile p = Profile.Parse("schema = 1\n[[scope]]\nmethod = \"Q4.GrassInstanceRenderer.Update\"\nview = \"drawn\"", "drawn.toml");
            Assert.Equal("Q4.GrassInstanceRenderer", p.Scopes[0].Type);
            Assert.Equal("Update", p.Scopes[0].Method);
            Assert.Equal(ScopeView.Drawn, p.Scopes[0].View);
        }

        [Theory]
        [InlineData("schema = 1\n[[scope]]\nmethod = \"Grass.Update\"\nview = \"drawn\"\nunless = [\"a.b\"]", "unless is for")]
        [InlineData("schema = 1\n[[scope]]\nmethod = \"Grass.Update\"\nview = \"drawn\"\nfrom = \"a.b\"", "from is for")]
        [InlineData("schema = 1\n[[scope]]\nmethod = \"Grass.Update\"\nview = \"draw\"", "clean, tracked, drawn, head_direction, eye, skipped or after_eyes")]
        public void Drawn_scope_mistakes_throw(string text, string expected)
        {
            ProfileException e = Assert.Throws<ProfileException>(() => Profile.Parse(text, "bad.toml"));
            Assert.Contains(expected, e.Message);
        }

        [Fact]
        public void First_person_faces_the_body_unless_it_faces_the_camera()
        {
            Assert.Equal(FirstPersonFacing.Body, Profile.Parse("schema = 1\n[first_person]\nbody = \"a.b\"", "body.toml").FirstPerson.Facing);
            Assert.Equal(FirstPersonFacing.Camera, Profile.Parse("schema = 1\n[first_person]\nbody = \"a.b\"\nfacing = \"camera\"", "cam.toml").FirstPerson.Facing);
        }

        [Fact]
        public void First_person_levels_about_the_world_unless_up_is_the_body()
        {
            Assert.False(Profile.Parse("schema = 1\n[first_person]\nbody = \"a.b\"", "world.toml").FirstPerson.UpFromBody);
            Assert.True(Profile.Parse("schema = 1\n[first_person]\nbody = \"a.b\"\nfacing = \"camera\"\nup = \"body\"", "body.toml").FirstPerson.UpFromBody);
        }

        [Theory]
        [InlineData("schema = 1\n[first_person]\nfov = 70", "needs body")]
        [InlineData("schema = 1\n[first_person]\nbody = \"a.b\"\nbone = \"Head\"\nbone_child = \"Bip001 Head\"", "in place of bone")]
        [InlineData("schema = 1\n[first_person]\nbody = \"a.b\"\nbone_child = \"\"", "in place of bone")]
        [InlineData("schema = 1\n[first_person]\neye = \"head\"", "eye must be")]
        [InlineData("schema = 1\n[first_person]\neye = \"game\"\nshrink_head = true\n[[module]]\nname = \"unity.vrising.camera\"", "shrink_head needs the eye on a bone")]
        [InlineData("schema = 1\n[first_person]\neye = \"game\"\nbody = \"a.b\"\n[[module]]\nname = \"unity.vrising.camera\"", "not read")]
        [InlineData("schema = 1\n[first_person]\neye = \"game\"", "needs a [[module]]")]
        [InlineData("schema = 1\n[first_person]\neye = \"game\"\n[[module]]\nname = \"unity.trailmakers.camera\"\neye_up_m = 1", "-0.5 to 0.5")]
        [InlineData("schema = 1\n[first_person]\neye = \"game\"\n[[module]]\nname = \"unity.trailmakers.camera\"\neye_forward_m = -1", "0 to 0.5")]
        [InlineData("schema = 1\n[first_person]\neye = \"game\"\n[[module]]\nname = \"unity.trailmakers.camera\"\n[[module]]\nname = \"unity.vrising.camera\"", "one of them")]
        [InlineData("schema = 1\n[[module]]\nname = \"unity.trailmakers.camera\"", "needs that section")]
        [InlineData("schema = 1\n[hide]\nnames = [\"Head\"]", "needs under")]
        [InlineData("schema = 1\n[hide]\nunder = \"a.b\"\nnames = []", "empty list")]
        [InlineData("schema = 1\n[first_person]\neye = \"game\"\n[[module]]\nname = \"unity.vrising.camera\"\nlook_at_upm = 1", "unknown key")]
        [InlineData("schema = 1\n[first_person]\neye = \"game\"\n[[module]]\nname = \"unity.vrising.camera\"\nlook_at_up_m = 4", "0 to 3")]
        [InlineData("schema = 1\n[first_person]\neye = \"game\"\n[[module]]\nname = \"unity.vrising.camera\"\n[[module]]\nname = \"unity.vrising.camera\"", "given twice")]
        [InlineData("schema = 1\n[first_person]\nbody = \"a.b\"\n[[module]]\nname = \"unity.vrising.camera\"", "needs that section")]
        [InlineData("schema = 1\n[first_person]\nbody = \"a.b\"\neye_offset_m = [0, 1]", "eye_offset_m")]
        [InlineData("schema = 1\n[first_person]\nbody = \"a.b\"\nfov = 200", "fov")]
        [InlineData("schema = 1\n[first_person]\nbody = \"a.b\"\nnear_clip_m = 0.5\nfar_clip_m = 0.5", "far_clip_m must be beyond near_clip_m")]
        [InlineData("schema = 1\n[hotkeys]\nfirst_person = \"V\"", "needs a [first_person]")]
        [InlineData("schema = 1\n[first_person]\nbody = \"a.b\"\nfacing = \"mouse\"", "facing must be")]
        [InlineData("schema = 1\n[first_person]\neye = \"game\"\nfacing = \"camera\"\n[[module]]\nname = \"unity.vrising.camera\"", "facing is not read")]
        [InlineData("schema = 1\n[first_person]\nbody = \"a.b\"\nup = \"planet\"", "up must be")]
        [InlineData("schema = 1\n[first_person]\neye = \"game\"\nup = \"body\"\n[[module]]\nname = \"unity.vrising.camera\"", "do not use")]
        [InlineData("schema = 1\n[first_person]\nbody = \"a.b\"\nup = \"body\"\n[[module]]\nname = \"unity.goose.first_person\"", "do not use")]
        [InlineData("schema = 1\n[[scope]]\nmethod = \"Player.FindHoverObject\"\nview = \"eye\"", "needs that section")]
        [InlineData("schema = 1\n[first_person]\nbody = \"a.b\"\n[[scope]]\nmethod = \"Player.FindHoverObject\"\nview = \"eye\"", "needs from")]
        [InlineData("schema = 1\n[[scope]]\nmethod = \"Game.Portal\"\nview = \"clean\"\nfrom = \"a.b\"", "from is for")]
        [InlineData("schema = 1\n[first_person]\nbody = \"a.b\"\nfacing = \"camera\"\n[[module]]\nname = \"unity.goose.first_person\"", "steers the eye itself")]
        [InlineData("schema = 1\n[first_person]\neye = \"game\"\n[[module]]\nname = \"unity.vrising.camera\"\n[[scope]]\nmethod = \"Player.FindHoverObject\"\nview = \"eye\"", "has none")]
        [InlineData("schema = 1\n[first_person]\nbody = \"a.b\"\n[[scope]]\nmethod = \"Player.FindHoverObject\"\nview = \"eyes\"", "head_direction, eye, skipped or after_eyes")]
        [InlineData("schema = 1\n[first_person]\nbody = \"a.b\"\n[[scope]]\nmethod = \"Player.FindHoverObject\"\nview = \"eye\"\nunless = [\"a.b\"]", "unless is for")]
        public void First_person_mistakes_throw(string text, string expected)
        {
            ProfileException e = Assert.Throws<ProfileException>(() => Profile.Parse(text, "bad.toml"));
            Assert.Contains(expected, e.Message);
        }

        [Theory]
        [InlineData("", "schema must be 1")]
        [InlineData("schema = 1\n[game]\nengine = \"unreal\"", "engine is unreal")]
        [InlineData("schema = 1\n[camera]\npaht = \"x.y\"", "paht")]
        [InlineData("schema = 1\n[[gate]]\nkind = \"while_tru\"\npath = \"a.b\"", "while_tru")]
        [InlineData("schema = 1\n[[gate]]\nkind = \"while_above\"\npath = \"a.b\"", "needs a number value")]
        [InlineData("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"a.b\"\nvalue = 2", "takes no value")]
        [InlineData("schema = 1\n[aim]\nlayers = [\"Default\"]\nmask = \"a.b\"", "not both")]
        [InlineData("schema = 1\n[[follow]]\nmultiplier = 2", "needs a component")]
        [InlineData("schema = 1\n[[follow]]\ncomponent = \"a.b\"\nmultiplier = 6", "0 to 5")]
        [InlineData("schema = 1\n[[follow]]\ncomponent = \"a.b\"\nmultiplier = 1\n[[follow]]\ncomponent = \"c.d\"\nmultiplier = 2", "must agree")]
        [InlineData("schema = 1\n[[scope]]\nmethod = \"Render\"\nview = \"clean\"", "Type.Method")]
        [InlineData("schema = 1\n[camera]\npath = \"Player\"", "names no member")]
        public void Mistakes_throw_with_the_file_and_what_is_wrong(string text, string expected)
        {
            ProfileException e = Assert.Throws<ProfileException>(() => Profile.Parse(text, "bad.toml"));
            Assert.StartsWith("bad.toml: ", e.Message);
            Assert.Contains(expected, e.Message);
        }

        [Fact]
        public void Reticle_takes_a_pointer_and_aim_takes_several_masks()
        {
            Profile p = Profile.Parse(@"
schema = 1
[reticle]
pointer = ""Game.UI.CursorRenderer._mousePos""
pointer_method = ""ProcessVertex""
[aim]
mask = [""Raycaster.Active.RaycastMask"", ""Raycaster.Active.BlockerMask""]
target = ""Raycaster.Active._targetHit""
[collision]
mask = ""Raycaster.Active.BlockerMask""
", "p.toml");
            Assert.Equal("Game.UI.CursorRenderer", p.Reticle.PointerType);
            Assert.Equal("_mousePos", p.Reticle.PointerField);
            Assert.Equal("ProcessVertex", p.Reticle.PointerMethod);
            Assert.Empty(p.Reticle.Elements);
            Assert.Equal(2, p.Aim.Mask.Count);
            Assert.Equal("Raycaster.Active._targetHit", p.Aim.Target.ToString());
            Assert.Contains("target needs [reticle] or [ads]", Assert.Throws<ProfileException>(() =>
                Profile.Parse("schema = 1\n[aim]\ntarget = \"Raycaster.Active._targetHit\"\n", "bad.toml")).Message);
            Assert.Single(p.Collision.Mask);
            Assert.Contains("needs pointer_method", Assert.Throws<ProfileException>(() =>
                Profile.Parse("schema = 1\n[reticle]\npointer = \"Cursor._pos\"\n", "bad.toml")).Message);
            Assert.Contains("pointer must be Type.field", Assert.Throws<ProfileException>(() =>
                Profile.Parse("schema = 1\n[reticle]\npointer = \"Cursor\"\npointer_method = \"Draw\"\n", "bad.toml")).Message);
        }

        [Fact]
        public void Backdrop_reads_the_sky_colour_and_the_meshes_to_fold()
        {
            Profile p = Profile.Parse(@"
schema = 1
[backdrop]
clear_color = ""find(Sky).material.GetColor(\""_HorColor\"")""
meshes = ""find_all(SkyMover)""
fold_deg = 120
far_clip_m = 1000
", "p.toml");
            Assert.Equal("find(Sky).material.GetColor(\"_HorColor\")", p.Backdrop.ClearColor.ToString());
            Assert.Equal("find_all(SkyMover)", p.Backdrop.Meshes.ToString());
            Assert.Equal(120, p.Backdrop.FoldDeg);
            Assert.Equal(1000, p.Backdrop.FarClipM);
            Profile colourOnly = Profile.Parse("schema = 1\n[backdrop]\nclear_color = \"Sky.horizon\"\n", "p.toml");
            Assert.Null(colourOnly.Backdrop.Meshes);
            Assert.Equal(0, colourOnly.Backdrop.FarClipM);
            Assert.Equal(90, Profile.Parse("schema = 1\n[backdrop]\nmeshes = \"find(SkyMover)\"\n", "p.toml").Backdrop.FoldDeg);
            Assert.Null(Profile.Parse("schema = 1\n", "p.toml").Backdrop);
        }

        [Theory]
        [InlineData("schema = 1\n[backdrop]\n", "needs clear_color")]
        [InlineData("schema = 1\n[backdrop]\nclear_color = \"Sky.horizon\"\nfold_deg = 90", "needs meshes")]
        [InlineData("schema = 1\n[backdrop]\nmeshes = \"find(SkyMover)\"\nfold_deg = 180", "below 180")]
        [InlineData("schema = 1\n[backdrop]\nmeshes = \"find(SkyMover)\"\nfold_deg = 0", "above 0")]
        [InlineData("schema = 1\n[backdrop]\nmeshes = \"find(SkyMover)\"\nfar_clip_m = 0", "far_clip_m must be above 0")]
        [InlineData("schema = 1\n[backdrop]\nclear_colour = \"Sky.horizon\"", "clear_colour")]
        public void Backdrop_mistakes_throw(string text, string expected)
        {
            ProfileException e = Assert.Throws<ProfileException>(() => Profile.Parse(text, "bad.toml"));
            Assert.Contains(expected, e.Message);
        }

        [Fact]
        public void Reticle_ui_camera_names_the_camera_that_draws_the_elements()
        {
            Profile p = Profile.Parse("schema = 1\n[reticle]\nelements = [\"RM.ui.crosshair\"]\nui_camera = \"RM.ui.hudCam\"\n", "p.toml");
            Assert.Equal("RM.ui.hudCam", p.Reticle.UiCamera.ToString());
            Assert.Null(Profile.Parse("schema = 1\n[reticle]\nelements = [\"HandReticle.main\"]\n", "p.toml").Reticle.UiCamera);
            Assert.Contains("ui_camera is the camera that draws the elements, so it needs elements or placed", Assert.Throws<ProfileException>(() =>
                Profile.Parse("schema = 1\n[reticle]\ndot = true\nui_camera = \"RM.ui.hudCam\"\n", "bad.toml")).Message);
        }

        [Fact]
        public void Reticle_placed_names_parts_the_game_puts_at_a_screen_point_itself()
        {
            Profile p = Profile.Parse("schema = 1\n[reticle]\nplaced = [\"find(Grapple).CrosshairIcon\"]\n", "p.toml");
            Assert.Equal("find(Grapple).CrosshairIcon", Assert.Single(p.Reticle.Placed).ToString());
            Assert.Empty(p.Reticle.Elements);
            Assert.Empty(Profile.Parse("schema = 1\n[reticle]\nelements = [\"HandReticle.main\"]\n", "p.toml").Reticle.Placed);
            Assert.Contains("needs elements, placed, imgui, a pointer, or dot = true", Assert.Throws<ProfileException>(() =>
                Profile.Parse("schema = 1\n[reticle]\ndistance_m = 50\n", "bad.toml")).Message);
        }

        [Fact]
        public void Reticle_keep_between_frames_keeps_the_elements_moved_between_frames()
        {
            Assert.True(Profile.Parse("schema = 1\n[reticle]\nelements = [\"P.instance.cursor\"]\nkeep_between_frames = true\n", "p.toml").Reticle.KeepBetweenFrames);
            Assert.False(Profile.Parse("schema = 1\n[reticle]\nelements = [\"P.instance.cursor\"]\n", "p.toml").Reticle.KeepBetweenFrames);
            Assert.Contains("so it needs elements", Assert.Throws<ProfileException>(() =>
                Profile.Parse("schema = 1\n[reticle]\ndot = true\nkeep_between_frames = true\n", "bad.toml")).Message);
            Assert.Contains("cannot go with placed", Assert.Throws<ProfileException>(() =>
                Profile.Parse("schema = 1\n[reticle]\nelements = [\"P.instance.cursor\"]\nplaced = [\"P.instance.icon\"]\nkeep_between_frames = true\n", "bad.toml")).Message);
            Assert.Contains("not ones drawn by a ui_camera", Assert.Throws<ProfileException>(() =>
                Profile.Parse("schema = 1\n[reticle]\nelements = [\"P.instance.cursor\"]\nui_camera = \"P.instance.hud\"\nkeep_between_frames = true\n", "bad.toml")).Message);
        }

        [Fact]
        public void Reticle_imgui_names_the_methods_that_draw_the_crosshair_in_OnGUI()
        {
            Profile p = Profile.Parse("schema = 1\n[reticle]\nimgui = [\"Crosshair.Draw\"]\n", "p.toml");
            Assert.Equal("Crosshair.Draw", Assert.Single(p.Reticle.Imgui));
            Assert.Empty(p.Reticle.Elements);
            Assert.Empty(Profile.Parse("schema = 1\n[reticle]\ndot = true\n", "p.toml").Reticle.Imgui);
            foreach (string bad in new[] { "Draw", "Crosshair.", ".Draw" })
            {
                Assert.Contains("must be Type.Method", Assert.Throws<ProfileException>(() =>
                    Profile.Parse("schema = 1\n[reticle]\nimgui = [\"" + bad + "\"]\n", "bad.toml")).Message);
            }
        }

        [Fact]
        public void Collision_takes_solid_to_and_a_follow_can_move_after_culling_and_with_the_view()
        {
            Profile p = Profile.Parse(@"
schema = 1
[collision]
mask = ""Game.grabMask""
solid_to = ""Player""
[[follow]]
component = ""Player.main.mask""
light = false
stage = ""pre_render""
[[follow]]
component = ""Player.main.torch""
", "c.toml");
            Assert.Equal("Player", p.Collision.SolidTo);
            Assert.True(p.Follows[0].AfterCull);
            Assert.False(p.Follows[1].AfterCull);
            Assert.False(p.Follows[0].Light);
            Assert.True(p.Follows[1].Light);
            Assert.Null(p.LightMultiplier);
            Assert.Contains("light = false turns with the view", Assert.Throws<ProfileException>(() =>
                Profile.Parse("schema = 1\n[[follow]]\ncomponent = \"a.b\"\nlight = false\nmultiplier = 1", "c.toml")).Message);
            Assert.Null(Profile.Parse("schema = 1\n[collision]\nradius_cm = 10", "c.toml").Collision.SolidTo);
            Assert.Contains("stage must be pre_cull or pre_render", Assert.Throws<ProfileException>(() =>
                Profile.Parse("schema = 1\n[[follow]]\ncomponent = \"a.b\"\nstage = \"render\"", "c.toml")).Message);
            Assert.Contains("solid_to must name a layer", Assert.Throws<ProfileException>(() =>
                Profile.Parse("schema = 1\n[collision]\nsolid_to = \"\"", "c.toml")).Message);
        }

        [Fact]
        public void Aim_takes_trigger_layers_or_every_trigger_but_not_both()
        {
            Profile p = Profile.Parse("schema = 1\n[aim]\ntrigger_layers = [\"Npc Hit Colliders\"]", "a.toml");
            Assert.Equal(new[] { "Npc Hit Colliders" }, p.Aim.TriggerLayers);
            Assert.False(p.Aim.Triggers);
            ProfileException e = Assert.Throws<ProfileException>(() =>
                Profile.Parse("schema = 1\n[aim]\ntriggers = true\ntrigger_layers = [\"Npc Hit Colliders\"]", "a.toml"));
            Assert.Contains("not both", e.Message);
        }

        [Fact]
        public void Load_finds_the_exe_stem_then_any_file_naming_the_exe()
        {
            string dir = Path.Combine(Path.GetTempPath(), "uht-unity-profiles-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(dir);
            try
            {
                File.WriteAllText(Path.Combine(dir, "Stem.toml"), "schema = 1\n[game]\nname = \"by stem\"");
                File.WriteAllText(Path.Combine(dir, "other.toml"), "schema = 1\n[game]\nname = \"by exe\"\nexe = \"A.exe\"\nalso_exe = [\"B.exe\"]");
                Assert.Equal("by stem", Profile.Load(dir, "Stem.exe").Name);
                Assert.Equal("by exe", Profile.Load(dir, "b.EXE").Name);
                File.WriteAllText(Path.Combine(dir, "glob.toml"), "schema = 1\n[game]\nname = \"by pattern\"\nexe = \"Game-Win?4-*.exe\"");
                Assert.Equal("by pattern", Profile.Load(dir, "game-win64-shipping.exe").Name);
                Assert.Equal("engine defaults (no profile in " + dir + " names Unknown.exe)", Profile.Load(dir, "Unknown.exe").Source);
                Assert.Equal("by stem", Profile.Load(dir, Path.Combine(dir, "Stem.exe")).Name);
                File.WriteAllText(Path.Combine(dir, "Beside.exe"), "x");
                File.WriteAllText(Path.Combine(dir, "beside.pak"), "x");
                File.WriteAllText(Path.Combine(dir, "files.toml"), "schema = 1\n[game]\nname = \"by files\"\nexe = \"Beside.exe\"\nfiles = [\"beside.pak\"]");
                Assert.Equal("by files", Profile.Load(dir, Path.Combine(dir, "Beside.exe")).Name);
                File.Delete(Path.Combine(dir, "beside.pak"));
                Assert.StartsWith("engine defaults", Profile.Load(dir, Path.Combine(dir, "Beside.exe")).Source);
                string absent = Path.Combine(dir, "absent");
                Assert.Equal("engine defaults (no profiles folder at " + absent + ", looking for Stem.exe)", Profile.Load(absent, "Stem.exe").Source);
            }
            finally
            {
                Directory.Delete(dir, true);
            }
        }

        [Fact]
        public void Load_refuses_the_game_profile_naming_eac_or_battleye()
        {
            Assert.Null(Profile.Parse("schema = 1\n[game]\nanticheat = [\"vac\"]", "t.toml").RefusedAntiCheat);
            Assert.Null(Profile.Parse("schema = 1\n[game]\nanticheat = []", "t.toml").RefusedAntiCheat);
            Assert.Null(new Profile().RefusedAntiCheat);
            string dir = Path.Combine(Path.GetTempPath(), "uht-unity-anticheat-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(dir);
            try
            {
                File.WriteAllText(Path.Combine(dir, "Be.toml"), "schema = 1\n[game]\nname = \"be\"\nanticheat = [\"vac\", \"battleye\"]");
                File.WriteAllText(Path.Combine(dir, "eac.toml"), "schema = 1\n[game]\nname = \"eac\"\nexe = \"EacGame.exe\"\nanticheat = [\"eac\"]");
                File.WriteAllText(Path.Combine(dir, "vac.toml"), "schema = 1\n[game]\nname = \"vac\"\nexe = \"Vac.exe\"\nanticheat = [\"vac\"]");
                // Every file is read to find these, the refused ones too.
                Assert.Equal("vac", Profile.Load(dir, "Vac.exe").Name);
                Assert.StartsWith("engine defaults", Profile.Load(dir, "Other.exe").Source);
                ProfileException be = Assert.Throws<ProfileException>(() => Profile.Load(dir, "Be.exe"));
                Assert.Contains("has BattlEye", be.Message);
                ProfileException eac = Assert.Throws<ProfileException>(() => Profile.Load(dir, "eacgame.EXE"));
                Assert.Contains("has Easy Anti-Cheat", eac.Message);
                Assert.Contains("never runs", eac.Message);
            }
            finally
            {
                Directory.Delete(dir, true);
            }
        }

        [Fact]
        public void Load_picks_between_profiles_for_one_exe_by_product_and_files()
        {
            Profile read = Profile.Parse("schema = 1\n[game]\nexe = \"G.exe\"\nproduct = \"KCD2\"\nfiles = [\"Data/*.pak\", \"../Engine\"]", "a.toml");
            Assert.Equal("KCD2", read.Product);
            Assert.Equal(new[] { "Data/*.pak", "../Engine" }, read.Files);
            foreach (string bad in new[] { "Data/../x", "C:/x", ".." })
            {
                Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[game]\nfiles = [\"" + bad + "\"]", "a.toml"));
            }
            Assert.Throws<ProfileException>(() => Profile.Parse("schema = 1\n[game]\nfiles = \"one\"", "a.toml"));

            string root = Path.Combine(Path.GetTempPath(), "uht-unity-facts-" + Guid.NewGuid().ToString("N"));
            string bin = Path.Combine(root, "Game", "Bin");
            string profiles = Path.Combine(root, "profiles");
            Directory.CreateDirectory(Path.Combine(bin, "Data"));
            Directory.CreateDirectory(Path.Combine(root, "Game", "Engine"));
            Directory.CreateDirectory(profiles);
            try
            {
                File.WriteAllText(Path.Combine(bin, "Data", "main.pak"), "x");
                File.WriteAllText(Path.Combine(profiles, "old.toml"), "schema = 1\n[game]\nname = \"old\"\nexe = \"Game.exe\"\nproduct = \"Game One\"");
                File.WriteAllText(Path.Combine(profiles, "new.toml"),
                    "schema = 1\n[game]\nname = \"new\"\nexe = \"Game.exe\"\nproduct = \"Game Two\"\nfiles = [\"data/*.PAK\", \"../Engine\"]");
                int asked = 0;
                Profile Find(string product, string exe = "game.exe") => Profile.Load(profiles, exe, () =>
                {
                    asked++;
                    return new Profile.ExeFacts { Directory = bin, Product = product };
                });
                Assert.Equal("old", Find("game one").Name);
                Assert.Equal("new", Find("Game Two").Name);
                Assert.StartsWith("engine defaults", Find("Game Three").Source);
                File.Delete(Path.Combine(bin, "Data", "main.pak"));
                Assert.StartsWith("engine defaults", Find("Game Two").Source);
                asked = 0;
                Assert.StartsWith("engine defaults", Find("Game Two", "Other.exe").Source);
                Assert.Equal(0, asked);
                File.WriteAllText(Path.Combine(profiles, "twin.toml"), "schema = 1\n[game]\nname = \"twin\"\nexe = \"Game.exe\"\nproduct = \"Game One\"");
                Assert.Throws<ProfileException>(() => Find("Game One"));
            }
            finally
            {
                Directory.Delete(root, true);
            }
        }
    }
}
