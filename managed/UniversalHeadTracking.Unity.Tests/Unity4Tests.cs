// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using UniversalHeadTracking.Unity;
using UniversalHeadTracking.Unity.Profiles;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class Unity4Tests
    {
        private const string Head = "schema = 1\n[camera]\npath = [\"Cam.main\"]\n";

        private static string Refusal(string body) => Unity4.Refusal(Profile.Parse(Head + body, "g.toml"));

        [Fact]
        public void The_Unity_4_host_runs_a_profile_that_needs_nothing_it_lacks()
        {
            Assert.Null(Refusal(""));
            // An NGUI or mesh crosshair is moved through its UI camera, which Unity 4 can do.
            Assert.Null(Refusal("[reticle]\nelements = [\"Hud.cross\"]\nui_camera = \"Hud.cam\"\n"));
            Assert.Null(Refusal("[reticle]\ndot = true\n"));
            Assert.Null(Refusal("[[module]]\nname = \"unity.tesla.movie_fit\"\n"));
        }

        [Theory]
        [InlineData("[apply]\npose_first = true\n", "pose_first")]
        [InlineData("[reticle]\nelements = [\"Hud.cross\"]\n", "uGUI")]
        [InlineData("[reticle]\nplaced = [\"Hud.cross\"]\n", "uGUI")]
        [InlineData("[hide]\nunder = \"Player.main\"\nnames = [\"head\"]\n", "[hide]")]
        [InlineData("[[module]]\nname = \"unity.photon.heads\"\ncharacters = \"P.all\"\n", "has only unity.tesla.movie_fit")]
        public void The_Unity_4_host_refuses_what_it_cannot_do_by_name(string body, string named)
        {
            string why = Refusal(body);
            Assert.NotNull(why);
            Assert.StartsWith("g.toml: ", why);
            Assert.Contains(named, why);
        }
    }
}
