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
    }
}
