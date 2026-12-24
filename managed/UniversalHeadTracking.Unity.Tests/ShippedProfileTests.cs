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

        // The horizon in a headset is the world's: drawn by it, one of these games would stand on its side.
        [Theory]
        [InlineData("SuperliminalSteam", null)]
        [InlineData("OuterWilds", "no one way that is up")]
        [InlineData("Subnautica", "no one way that is up")]
        [InlineData("Zeepkist", "several players")]
        public void A_game_the_player_cannot_be_inside_of_says_why(string stem, string why)
        {
            string path = Files().Find(f => Path.GetFileNameWithoutExtension(f) == stem);
            string said = Profile.Parse(File.ReadAllText(path), path).NoInside;
            if (why == null) Assert.Null(said);
            else Assert.Contains(why, said);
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
