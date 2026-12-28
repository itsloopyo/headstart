// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Linq;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class LensPassesTests
    {
        private class RenderTexture { }

        // As Painscreek has them: a class for all of its effects, whose drawing each one has its own of.
        private abstract class Effect
        {
            protected virtual void OnRenderImage(RenderTexture from, RenderTexture to) { }
        }

        private class Edges : Effect
        {
            protected override void OnRenderImage(RenderTexture from, RenderTexture to) { }
        }

        private class Outlines : Effect
        {
            protected override void OnRenderImage(RenderTexture from, RenderTexture to) { }
        }

        private class Standard
        {
            private void OnRenderImage(RenderTexture from, RenderTexture to) { }
        }

        private class DrawsNothing : Effect { }

        private static string[] Found(Dictionary<string, Type> game) =>
            LensPasses.In(name => game.TryGetValue(name, out Type t) ? t : null).Select(m => m.DeclaringType.Name).ToArray();

        // Painscreek was dark towards the edges and had coloured outlines in the headset (2026-12-28).
        [Fact]
        public void Dark_edges_and_coloured_outlines_are_found_by_their_class()
        {
            Assert.Equal(new[] { "Edges", "Outlines" }, Found(new Dictionary<string, Type> { { "Colorful.FastVignette", typeof(Edges) }, { "Colorful.ChromaticAberration", typeof(Outlines) } }));
            Assert.Equal(new[] { "Standard" }, Found(new Dictionary<string, Type> { { "UnityStandardAssets.ImageEffects.VignetteAndChromaticAberration", typeof(Standard) } }));
            Assert.Equal(new[] { "Standard" }, Found(new Dictionary<string, Type> { { "VignetteAndChromaticAberration", typeof(Standard) } }));
            Assert.Empty(Found(new Dictionary<string, Type>()));
        }

        private class Renamed
        {
            protected void On_RenderImage(RenderTexture from, RenderTexture to) { }
        }

        private class Tacomas : Renamed
        {
            private void OnRenderImage(RenderTexture from, RenderTexture to) { }
        }

        [Theory]
        [InlineData("VignetteAndChromaticAberration")]
        [InlineData("DepthOfField")]
        public void Tacoma_draws_them_with_its_own_and_not_with_the_ones_they_are_made_from(string effect) =>
            Assert.Equal(new[] { "Tacomas" }, Found(new Dictionary<string, Type> { { "UnityStandardAssets.ImageEffects." + effect, typeof(Renamed) }, { "Tac" + effect, typeof(Tacomas) } }));

        [Fact]
        public void The_grain_of_Tacomas_recordings_stays() =>
            Assert.Empty(Found(new Dictionary<string, Type> { { "UnityStandardAssets.ImageEffects.NoiseAndGrain", typeof(Renamed) }, { "TacNoiseAndGrain", typeof(Tacomas) } }));

        // Valheim, Pathologic 2 and Firewatch have the first, Green Hell the second, Firewatch the third.
        [Theory]
        [InlineData("DepthOfField")]
        [InlineData("DepthOfFieldDeprecated")]
        [InlineData("NoiseAndGrain")]
        public void Focus_and_film_grain_are_found_by_their_class(string effect) =>
            Assert.Equal(new[] { "Standard" }, Found(new Dictionary<string, Type> { { "UnityStandardAssets.ImageEffects." + effect, typeof(Standard) } }));

        // Patching the drawing that all of a game's effects share would take every one of them away.
        [Fact]
        public void An_effect_without_a_drawing_of_its_own_is_left_alone() =>
            Assert.Empty(Found(new Dictionary<string, Type> { { "Colorful.FastVignette", typeof(DrawsNothing) } }));

        // It is the look of a screen in the level.
        [Fact]
        public void Superliminals_chess_machine_keeps_its_picture() =>
            Assert.Empty(Found(new Dictionary<string, Type> { { "ColorBleedAndCA", typeof(Standard) } }));
    }
}
