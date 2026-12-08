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
    // The IL2CPP backend reads the same schema in C++ (native/unity-il2cpp/src/profile.cpp).
    // Its profiles parse here too, as Mono profiles, so the two readers cannot drift apart
    // on what a profile may say.
    public class Il2cppProfileTests
    {
        private const string Engine = "engine = \"unity-il2cpp\"";

        [Fact]
        public void Every_il2cpp_profile_parses_with_the_mono_schema()
        {
            List<string> files = ShippedProfileDirs.Files("unity-il2cpp");
            Assert.NotEmpty(files);
            var bad = new List<string>();
            foreach (string path in files)
            {
                string text = File.ReadAllText(path);
                if (!text.Contains(Engine))
                {
                    bad.Add(path + ": [game] does not say " + Engine);
                    continue;
                }
                try
                {
                    Profile.Parse(text.Replace(Engine, "engine = \"unity\""), path);
                }
                catch (ProfileException e)
                {
                    bad.Add(e.Message);
                }
            }
            Assert.True(bad.Count == 0, string.Join(Environment.NewLine, bad));
        }
    }
}
