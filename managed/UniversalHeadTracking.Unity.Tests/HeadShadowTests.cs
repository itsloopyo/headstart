// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.IO;
using System.Runtime.CompilerServices;
using System.Text.RegularExpressions;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    // Valheim's first person cast a shadow with no head: the bone shrunk out of the view is shrunk in the shadow too.
    public class HeadShadowTests
    {
        private static string StandIn(string bone) => bone == "Head" || bone == "Jaw" ? "whole " + bone : null;

        [Fact]
        public void A_mesh_on_the_head_skins_to_the_whole_head_and_the_characters_own_body()
        {
            var bones = new[] { "Hips", "Neck", "Head", null, "Jaw" };
            Assert.Equal(new[] { "Hips", "Neck", "whole Head", null, "whole Jaw" }, StandInBones.In(bones, StandIn));
            Assert.Equal(new[] { "Hips", "Neck", "Head", null, "Jaw" }, bones);
        }

        [Fact]
        public void A_mesh_that_is_not_on_the_head_needs_no_copy() =>
            Assert.Null(StandInBones.In(new[] { "Hips", null, "Foot" }, StandIn));

        // The calls into Unity that cannot be made here, read in the source.
        [Fact]
        public void The_shadow_follows_the_head_while_it_is_shrunk_and_goes_when_it_is_whole()
        {
            string body = Regex.Match(Source("FirstPerson.cs"), @"public void ShrinkHead\(bool atEye\)\s*\{(.*?)\n        \}", RegexOptions.Singleline).Groups[1].Value;
            Assert.Matches(@"if \(!on\)\s*\{[^}]*if \(!_section\.OnItem \|\| hideBody\) _shadow\?\.Drop\(\);\s*return;\s*\}", body);
            Assert.Matches(@"_shadow\?\.Follow\(_body, target, _shrunkScale\);\s*$", body);
        }

        // Each split-screen player's head is whole again after its own camera's render, and Unity culls
        // the shadows before that render: the copies have to be there already.
        [Fact]
        public void A_split_screen_players_shadow_stands_between_renders_and_goes_when_first_person_does()
        {
            string source = Source("FirstPerson.cs");
            Assert.Contains("if (section.ShrinkHead) _shadow = new HeadShadow(label);", source);
            Assert.Matches(@"_shrunkFrame = Time\.frameCount;\s*_shadow\?\.Follow\(", source);
            Assert.Contains("if (Time.frameCount - _shrunkFrame > ShadowKeptFrames) _shadow?.Drop();", Regex.Match(source, @"public void ReadOnItem\(\)\s*\{(.*?)\n        \}", RegexOptions.Singleline).Groups[1].Value);
            Assert.Contains("_shadow?.Drop();", Regex.Match(source, @"public void Lost\(\)\s*\{(.*?)\n        \}", RegexOptions.Singleline).Groups[1].Value);
        }

        // Risk of Rain 2's model is no child of its body.
        [Fact]
        public void A_model_apart_from_its_body_is_looked_over_from_its_own_root() =>
            Assert.Matches(@"model = head\.IsChildOf\(body\) \? body : Top\(head\);[^;]*in model\.GetComponentsInChildren<Renderer>\(true\)", Source("HeadShadow.cs"));

        [Fact]
        public void A_copy_is_never_drawn() =>
            Assert.Matches(@"Engine\.CastOnlyShadows\(caster\);\s*_copies\.Add\(", Source("HeadShadow.cs"));

        private static string Source(string file, [CallerFilePath] string here = "") =>
            File.ReadAllText(Path.GetFullPath(Path.Combine(Path.GetDirectoryName(here), "..", "UniversalHeadTracking.Unity", "Runtime", file))).Replace("\r\n", "\n");
    }
}
