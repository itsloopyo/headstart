// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// The dark edges of Beautify for URP, which YAPYAP has. They are two numbers of an effect that also does the
    /// sharpening, the colours and the outline, so only those two are 0, and only while the effect reads them. A
    /// colour the game gives its edges (YAPYAP's Scout Eye) goes with them. The strengths of its fade and its blink
    /// stay: a game closes the player's eyes with them, and at 0 the blink's lids have a harder edge.
    /// </summary>
    internal sealed class BeautifyEdges
    {
        private const string Effect = "Beautify.Universal.Beautify";
        // TypeIndex has a type inside another after a dot.
        private const string Pass = "Beautify.Universal.BeautifyRendererFeature.BeautifyRenderPass";
        private static readonly string[] Rings = { "vignettingOuterRing", "vignettingInnerRing" };

        // The first picks the shader and its numbers, the second reads the rings once more while a fade or a blink is on.
        private static readonly string[] Reads = { "UpdateMaterialProperties", "DoVignette" };

        private readonly FieldInfo _blended;
        private readonly LensDirt[] _rings;

        /// <summary>The methods that read the two numbers.</summary>
        public List<MethodInfo> Readers { get; }

        private BeautifyEdges(FieldInfo blended, LensDirt[] rings, List<MethodInfo> readers)
        {
            _blended = blended;
            _rings = rings;
            Readers = readers;
        }

        /// <summary>Null for a game without it.</summary>
        public static BeautifyEdges Of(Func<string, Type> types)
        {
            const BindingFlags any = BindingFlags.Static | BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly;
            Type effect = types(Effect), pass = types(Pass);
            FieldInfo blended = pass?.GetField("beautify", BindingFlags.Static | BindingFlags.Public | BindingFlags.NonPublic);
            if (effect == null || blended == null || blended.FieldType != effect) return null;
            var rings = new LensDirt[Rings.Length];
            for (int i = 0; i < rings.Length; i++)
            {
                rings[i] = LensDirt.Of(effect, Rings[i]);
                if (rings[i] == null) return null;
            }
            var readers = new List<MethodInfo>();
            foreach (string name in Reads)
            {
                MethodInfo m = pass.GetMethod(name, any);
                if (m == null) return null;
                readers.Add(m);
            }
            return new BeautifyEdges(blended, rings, readers);
        }

        /// <summary>What the game had, and on which object.</summary>
        internal sealed class Taken
        {
            public object Effect;
            public float[] Own;
        }

        /// <summary>Before a reader runs. PutBack takes the answer, which is null where nothing was taken.</summary>
        public Taken TakeOff()
        {
            object effect = _blended.GetValue(null);
            if (effect == null) return null;
            var own = new float[_rings.Length];
            for (int i = 0; i < own.Length; i++)
            {
                own[i] = _rings[i].Get(effect);
                _rings[i].Set(effect, 0f);
            }
            return new Taken { Effect = effect, Own = own };
        }

        public void PutBack(Taken taken)
        {
            if (taken == null) return;
            for (int i = 0; i < taken.Own.Length; i++) _rings[i].Set(taken.Effect, taken.Own[i]);
        }
    }
}
