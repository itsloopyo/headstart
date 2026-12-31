// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Reflection;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// Hx Volumetric Lighting mixes its light with the last picture's, which with two eyes is the other eye's. Its own
    /// switch for that is no way out: with TemporalSampling off it lets go of the texture it keeps the last picture in,
    /// and with MapToLDR on still draws into it, which then is the screen. The light lay over the HUD there, and its
    /// depth hid text that has a depth test. So the switch stays, and each picture is drawn as the first of all.
    /// </summary>
    internal sealed class LightHistory
    {
        /// <summary>Runs before each picture, and has the light drawn by the fields below.</summary>
        public readonly MethodInfo Before;
        private readonly FieldInfo _first, _dither, _ditherStep;

        private LightHistory(MethodInfo before, FieldInfo first, FieldInfo dither, FieldInfo ditherStep)
        {
            Before = before;
            _first = first;
            _dither = dither;
            _ditherStep = ditherStep;
        }

        /// <summary>Null in a game without it.</summary>
        public static LightHistory Of(Func<string, Type> types)
        {
            const BindingFlags own = BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic;
            Type t = types("HxVolumetricCamera");
            MethodInfo before = t?.GetMethod("OnPreCull", own, null, Type.EmptyTypes, null);
            FieldInfo first = t?.GetField("TemporalFirst", own), dither = t?.GetField("currentDitherOffset", own), step = t?.GetField("DitherSpeed", own);
            return before == null || first == null ? null : new LightHistory(before, first, dither, step);
        }

        /// <summary>The next picture is mixed with none, and has the grain that every other one has.</summary>
        public void Restart(object light)
        {
            _first.SetValue(light, true);
            // It takes a step before each picture, for the mixing to even out.
            if (_dither != null && _ditherStep != null) _dither.SetValue(light, -(float)_ditherStep.GetValue(light));
        }
    }
}
