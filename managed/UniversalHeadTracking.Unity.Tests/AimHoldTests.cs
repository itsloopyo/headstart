// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;
using UniversalHeadTracking.Unity.Profiles;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class AimHoldTests
    {
        private readonly List<string> _lines = new List<string>();

        private AimHold NewHold() => new AimHold(_lines.Add);

        private int Count(string line) => _lines.FindAll(l => l == line).Count;

        [Fact]
        public void A_part_never_asked_for_is_never_logged()
        {
            AimHold hold = NewHold();
            hold.Ready("crosshair");
            Assert.Null(hold.NotInPlace());
            Assert.Empty(_lines);
        }

        [Fact]
        public void A_missing_part_is_out_until_ready_and_again_when_it_stands_down()
        {
            AimHold hold = NewHold();
            hold.Missing("crosshair", "the HUD was not found");
            hold.Missing("crosshair", "the HUD was not found");
            Assert.Equal("the crosshair is not in place (the HUD was not found)", hold.NotInPlace());

            hold.Ready("crosshair");
            hold.Ready("crosshair");
            Assert.Null(hold.NotInPlace());

            hold.Missing("crosshair", "the canvas went");
            Assert.Equal("the crosshair is not in place (the canvas went)", hold.NotInPlace());

            Assert.Equal(1, Count("aim part: crosshair not in place (the HUD was not found); head tracking goes on without it"));
            Assert.Equal(1, Count("feature: crosshair off: the HUD was not found"));
            Assert.Equal(1, Count("aim part: crosshair in place"));
            Assert.Equal(1, Count("feature: crosshair on"));
            Assert.Equal(1, Count("aim part: crosshair not in place (the canvas went); head tracking goes on without it"));
            Assert.True(hold.IsMissing("crosshair"));
        }

        [Fact]
        public void A_required_part_is_out_until_installed()
        {
            AimHold hold = NewHold();
            hold.Require("aim");
            hold.Require("aim");
            Assert.Equal("the aim is not in place (not installed yet)", hold.NotInPlace());
            hold.Ready("aim");
            Assert.Null(hold.NotInPlace());
            Assert.Equal(1, Count("aim part: aim not in place (not installed yet); head tracking goes on without it"));
            Assert.Equal(1, Count("aim part: aim in place"));
        }

        [Fact]
        public void A_path_naming_what_the_game_lacks_is_out_until_it_reads_and_a_null_is_not()
        {
            AimHold hold = NewHold();
            var answers = new Dictionary<string, PathValue>
            {
                ["Hud.Cross"] = PathValue.MissingAt("no type Hud is loaded"),
                ["Hud.Dot"] = new PathValue { Status = PathStatus.Null, Detail = "Hud.Dot is null" },
            };
            var paths = new List<string> { "Hud.Cross", "Hud.Dot" };
            hold.CheckPaths("crosshair", paths, p => answers[p]);
            Assert.Equal("the crosshair is not in place (Hud.Cross names what the game does not have: no type Hud is loaded)", hold.NotInPlace());
            Assert.Equal(new List<string> { "Hud.Cross" }, paths);

            answers["Hud.Cross"] = PathValue.Of(new object());
            hold.CheckPaths("crosshair", paths, p => answers[p]);
            Assert.Null(hold.NotInPlace());
            Assert.Empty(paths);

            answers["Hud.Cross"] = PathValue.MissingAt("no type Hud is loaded");
            hold.CheckPaths("crosshair", paths, p => answers[p]);
            Assert.Null(hold.NotInPlace());
        }
    }
}
