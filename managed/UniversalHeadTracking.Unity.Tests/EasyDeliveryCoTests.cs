// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;
using System.IO;
using UniversalHeadTracking.Unity.Profiles;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class EasyDeliveryCoTests
    {
        [Fact]
        public void The_profile_names_the_Game_Pass_package_and_the_exe_it_runs()
        {
            string path = ShippedProfileDirs.Find("unity", "EasyDeliveryCo.toml");
            TomlTable game = (TomlTable)Toml.Parse(File.ReadAllText(path))["game"];
            Assert.Equal("OroInteractive.20054D907281A", game["microsoft"]);
            Assert.Equal("EasyDeliveryCo.exe", game["exe"]);
        }

        // Tracked would leave the transform clean, and the game drops the points behind it. The coins of
        // a payment go through sHUD.WorldToHUDPoint too and the dialogue waits for them, so only the
        // methods that draw are scoped.
        [Fact]
        public void Only_what_draws_the_words_and_icons_on_the_world_reads_the_camera_as_drawn()
        {
            List<Scope> scopes = FirstPersonHoldTests.Shipped("EasyDeliveryCo.toml").Scopes;
            Assert.All(scopes, s => Assert.Equal(ScopeView.Drawn, s.View));
            Assert.Equal(
                new[] { "sHUD.DrawWorldPointMarker", "sHUD.DrawWorldPointLabel", "sHUD.DrawWorldPointSprite", "RoadSign.Update" },
                scopes.ConvertAll(s => s.Type + "." + s.Method));
        }
    }
}
