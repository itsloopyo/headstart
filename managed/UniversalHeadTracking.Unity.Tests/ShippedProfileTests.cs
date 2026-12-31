// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.IO;
using System.Runtime.CompilerServices;
using UniversalHeadTracking.Unity.Profiles;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class ShippedProfileTests
    {
        private static List<string> Files()
        {
            List<string> files = ShippedProfileDirs.Files("unity");
            Assert.NotEmpty(files);
            return files;
        }

        // At 1 the player stood 4.46 m tall at the eyes in VR, a giant (2026-12-27).
        [Fact]
        public void The_Forest_is_two_and_a_half_units_to_a_metre() =>
            Assert.Equal(2.5, FirstPersonHoldTests.Shipped("TheForest.toml").Vr.Scale);

        // At 1 every door was over 3 m high in VR and the player felt small (2026-12-31).
        [Fact]
        public void Wobbly_Life_is_one_and_a_half_units_to_a_metre() =>
            Assert.Equal(1.5, FirstPersonHoldTests.Shipped("Wobbly Life.toml").Vr.Scale);

        // Looking down in a headset cut Henry's chest and arms open (2026-12-31).
        [Fact]
        public void Firewatch_draws_Henrys_chest_and_arms_whole_in_a_headset() =>
            Assert.Equal(0.05, FirstPersonHoldTests.Shipped("Firewatch.toml").Vr.NearClipM);

        // The player's own shoulder straps hung across the view as black shapes when the head leaned back (2026-12-27).
        [Fact]
        public void The_Forest_leaves_the_backpack_out_in_a_headset() =>
            Assert.Contains("char_Backpack1", Assert.Single(FirstPersonHoldTests.Shipped("TheForest.toml").Vr.Without).ToString());

        // The eyes were inside the character's neck, which was cut open (2026-12-30).
        [Fact]
        public void Below_Zeros_eyes_are_above_the_neck_in_a_headset()
        {
            VrSection vr = FirstPersonHoldTests.Shipped("SubnauticaZero.toml").Vr;
            Assert.Equal(new[] { 0.0, 0.15, 0.10 }, vr.EyeOffsetM);
            Assert.Equal(0.05, vr.NearClipM);
        }

        // Their vehicles stood up to 42 degrees to one side of the view (2026-12-27).
        [Theory]
        [InlineData("SubnauticaZero.toml")]
        [InlineData("Subnautica.toml")]
        public void Subnauticas_view_turns_with_its_vehicles(string profile) =>
            Assert.Equal(new[] { "Player.main.IsPiloting()", "Player.main.cinematicModeActive", "MainCameraControl.main.cinematicMode" },
                FirstPersonHoldTests.Shipped(profile).Vr.Carried.ConvertAll(p => p.ToString()));

        // The ship stood 42 degrees to one side of the view while it was flown (2026-12-28).
        [Fact]
        public void Outer_Wilds_view_turns_with_the_ship_and_with_what_the_game_looks_at() =>
            Assert.Equal(new[] { "PlayerState.AtFlightConsole()", "PlayerState.UsingShipComputer()", "PlayerState.IsPlayerCameraLockingOn()", "PlayerState.IsGrabbedByGhost()", "OWInput.IsInputMode(\"StationaryProbeLauncher\")" },
                FirstPersonHoldTests.Shipped("OuterWilds.toml").Vr.Carried.ConvertAll(p => p.ToString()));

        // Timber Hearth turned the aim 8 degrees a minute out of the middle of the view (2026-12-28).
        [Fact]
        public void Outer_Wilds_view_turns_with_the_planet_under_the_player() =>
            Assert.Equal("Locator.GetPlayerController().GetGroundBody()", FirstPersonHoldTests.Shipped("OuterWilds.toml").Vr.Ground.ToString());

        // Zooming the signalscope put the player out of the game and onto the flat screen (2026-12-28).
        [Fact]
        public void Outer_Wilds_signalscope_zooms_in_a_glass_and_holds_the_head_on_the_flat_screen_alone()
        {
            Profile p = FirstPersonHoldTests.Shipped("OuterWilds.toml");
            string zoomed = Assert.Single(p.Vr.Glass).ToString();
            Assert.True(Assert.Single(p.Gates.FindAll(g => g.Path.ToString() == zoomed)).FlatOnly);
            // Without the gate the game's flat edge round the scope would stand before the player as a black rectangle.
            foreach (string edge in new[] { "SignalZoomVignette", "SignalScopeTrimLeft", "SignalScopeTrimRight" })
                Assert.Single(p.Vr.Without.FindAll(w => w.ToString().Contains("\"" + edge + "\"")));
            // The glass covered the line the signalscope is there to show.
            Assert.Equal(new[] { "find(SignalscopeReticleController)._scopeDistanceText", "find(HUDCanvas)._nonHudSignalscopeUI" }, p.Vr.UnderGlass.ConvertAll(u => u.Path.ToString()));
            Assert.Equal(new[] { 0.115, 0.235 }, p.Vr.UnderGlass.ConvertAll(u => u.Top));
        }

        // Each eye's clouds went on from the other eye's, and tore into stripes as the head turned (2026-12-30).
        [Fact]
        public void Below_Zeros_eyes_each_read_their_own_last_clouds()
        {
            StereoSection stereo = FirstPersonHoldTests.Shipped("SubnauticaZero.toml").Stereo;
            Assert.Equal(new[] { "_CloudTex" }, stereo.PerEyeTextures);
            Assert.Equal(new[] { "VolumeCloudOnCamera.blitMat" }, stereo.PerEyeRestart);
            Assert.Contains("VolumeCloudOnCamera.prevV", stereo.PerEye);
        }

        // The rest of m_Logic has the player's brightness setting.
        [Fact]
        public void Painscreek_photo_camera_has_an_eye_adaptation_of_its_own() =>
            Assert.Equal(new[] { "m_Meshes", "m_CurrentWidth", "m_CurrentHeight", "m_BrightnessRT", "m_PreviousBrightnessRT" },
                FirstPersonHoldTests.Shipped("Painscreek.toml").Vr.GlassFields.ConvertAll(f => f.Replace("DeluxeEyeAdaptation.m_Logic.", "")));

        [Fact]
        public void Every_shipped_profile_parses_and_names_its_exe()
        {
            var bad = new List<string>();
            foreach (string path in Files())
            {
                try
                {
                    Profile p = Profile.Parse(File.ReadAllText(path), path);
                    string stem = Path.GetFileNameWithoutExtension(path);
                    if (p.Name.Length == 0) bad.Add(path + ": [game] has no name");
                    if (!p.Exes.Exists(e => string.Equals(Path.GetFileNameWithoutExtension(e), stem, StringComparison.OrdinalIgnoreCase)))
                        bad.Add(path + ": named for no exe its [game] lists");
                }
                catch (ProfileException e)
                {
                    bad.Add(e.Message);
                }
            }
            Assert.True(bad.Count == 0, string.Join(Environment.NewLine, bad));
        }

        [Theory]
        [InlineData("SuperliminalSteam")]
        [InlineData("OuterWilds")]
        [InlineData("Shipbreaker")]
        [InlineData("Subnautica")]
        [InlineData("SubnauticaZero")]
        [InlineData("Wobbly Life")]
        [InlineData("Zeepkist")]
        public void The_player_can_be_inside_of(string stem)
        {
            string path = Files().Find(f => Path.GetFileNameWithoutExtension(f) == stem);
            Assert.Null(Profile.Parse(File.ReadAllText(path), path).NoInside);
        }

        // The head's collider is a ball of 0.48 m radius centred 0.45 m above the bone the eye is measured from.
        // At 0.25 m up a driver saw the dashboard and little of the road (2026-12-30).
        [Fact]
        public void Wobbly_Lifes_driver_sees_over_the_dashboard_from_inside_the_head()
        {
            string path = Files().Find(f => Path.GetFileNameWithoutExtension(f) == "Wobbly Life");
            double[] eye = Profile.Parse(File.ReadAllText(path), path).FirstPerson.EyeOffsetM;
            Assert.True(eye[1] >= 0.6, "the eye is " + eye[1] + " m above the head bone");
            double fromCentre = Math.Sqrt(eye[0] * eye[0] + (eye[1] - 0.45) * (eye[1] - 0.45) + eye[2] * eye[2]);
            Assert.True(fromCentre < 0.3, "the eye is " + fromCentre + " m from the middle of the head");
        }

        // Its bonnet camera was taken for a first person until the owner looked for one (2026-12-30).
        [Fact]
        public void Zeepkists_driver_has_a_first_person_that_banks_with_the_soapbox_and_looks_back()
        {
            string path = Files().Find(f => Path.GetFileNameWithoutExtension(f) == "Zeepkist");
            FirstPersonSection f = Profile.Parse(File.ReadAllText(path), path).FirstPerson;
            Assert.True(f.OnItem);
            Assert.Equal(FirstPersonFacing.Body, f.Facing);
            Assert.True(f.UpFromBody);
            Assert.Equal("$item.cc.cameraManager.lookingBack", f.LookBehind.ToString());
            // Past what a float can tell apart (2^24) the sun and its shadows went out.
            Assert.True(f.FarClipM > 0 && f.FarClipM / f.NearClipM < 1 << 24, "far over near is " + f.FarClipM / f.NearClipM);
        }

        [Fact]
        public void No_two_profiles_claim_one_exe()
        {
            var seen = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            var clashes = new List<string>();
            foreach (string path in Files())
            {
                foreach (string exe in Profile.Parse(File.ReadAllText(path), path).Exes)
                {
                    if (seen.TryGetValue(exe, out string other)) clashes.Add(exe + " is claimed by " + other + " and " + path);
                    seen[exe] = path;
                }
            }
            Assert.True(clashes.Count == 0, string.Join(Environment.NewLine, clashes));
        }

        // The eye sits against the player's own collider, and a trace that starts at the eye stops on
        // it: Painscreek's dot left the screen on any lean with the view down at a desk (2026-12-21).
        [Fact]
        public void An_aim_traced_from_the_eye_says_how_it_passes_the_players_own_body()
        {
            var bad = new List<string>();
            foreach (string path in Files())
            {
                AimSection a = Profile.Parse(File.ReadAllText(path), path).Aim;
                if (a.MinDistanceM == 0 && a.Skip == null && a.Target == null && a.Mask.Count == 0 &&
                    a.Layers.Count == 0 && a.ExcludeLayers.Count == 0)
                    bad.Add(path + ": [aim] min_distance_m = 0 on Unity's default layers needs skip, the game's own pick as target, or a mask or layers without the player");
            }
            Assert.True(bad.Count == 0, string.Join(Environment.NewLine, bad));
        }
    }
}
