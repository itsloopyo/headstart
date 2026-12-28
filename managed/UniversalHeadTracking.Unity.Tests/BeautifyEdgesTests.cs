// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Linq;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    // YAPYAP's edges were 25 to 30% darker than the middle in a headset (2026-12-28).
    public class BeautifyEdgesTests
    {
        private class Parameter
        {
            public virtual float value { get; set; }
        }

        private sealed class Effect
        {
            public Parameter vignettingOuterRing = new Parameter { value = 0.325f };
            public Parameter vignettingInnerRing = new Parameter { value = 0.925f };
            public Parameter vignettingFade = new Parameter { value = 0.01f };
            public Parameter vignettingBlink = new Parameter { value = 0.5f };
            public Parameter sharpenIntensity = new Parameter { value = 3f };
        }

        private sealed class Pass
        {
            private static Effect beautify;
            public static void Blend(Effect e) => beautify = e;
            public void UpdateMaterialProperties(object cam) { }
            private static void DoVignette() { }
        }

        private sealed class OtherPass
        {
            private static Effect beautify = null;
            public static bool Any => beautify != null;
            public void UpdateMaterialProperties(object cam) { }
        }

        private static BeautifyEdges In(Type effect, Type pass)
        {
            var game = new Dictionary<string, Type> { ["Beautify.Universal.Beautify"] = effect, ["Beautify.Universal.BeautifyRendererFeature.BeautifyRenderPass"] = pass };
            return BeautifyEdges.Of(name => game[name]);
        }

        [Fact]
        public void Only_the_two_rings_are_none_and_the_games_values_come_back()
        {
            BeautifyEdges edges = In(typeof(Effect), typeof(Pass));
            var e = new Effect();
            Pass.Blend(e);
            float[] own = edges.TakeOff();
            Assert.Equal(new[] { 0f, 0f, 0.01f, 0.5f, 3f }, Values(e));
            edges.PutBack(own);
            Assert.Equal(new[] { 0.325f, 0.925f, 0.01f, 0.5f, 3f }, Values(e));
            Assert.Equal(new[] { "UpdateMaterialProperties", "DoVignette" }, edges.Readers.Select(m => m.Name));
        }

        [Fact]
        public void Nothing_is_taken_before_the_effect_has_its_values()
        {
            BeautifyEdges edges = In(typeof(Effect), typeof(Pass));
            Pass.Blend(null);
            Assert.Null(edges.TakeOff());
            edges.PutBack(null);
        }

        [Fact]
        public void A_game_without_it_or_with_another_version_is_left_alone()
        {
            Assert.Null(In(null, null));
            Assert.Null(In(typeof(Effect), null));
            Assert.Null(In(typeof(Effect), typeof(OtherPass)));
            Assert.Null(In(typeof(OtherPass), typeof(Pass)));
        }

        private static float[] Values(Effect e) =>
            new[] { e.vignettingOuterRing.value, e.vignettingInnerRing.value, e.vignettingFade.value, e.vignettingBlink.value, e.sharpenIntensity.value };
    }
}
