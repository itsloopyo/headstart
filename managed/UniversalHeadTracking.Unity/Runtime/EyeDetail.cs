// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// [vr] flat_detail: Unity picks a mesh's level of detail by how much of the picture's height it fills. An eye of a
    /// headset sees much higher than the game's camera, so by itself it takes a mesh for one that is further off. While
    /// the eyes are drawn the game's bias for that is raised by as much as they see more, and a level changes as far
    /// from the player as at the game's own field of view.
    /// </summary>
    internal sealed class EyeDetail
    {
        private const double HalfDegToRad = Math.PI / 360.0;

        private readonly Func<float> _get;
        private readonly Action<float> _set;
        private float _was, _ours;
        private bool _held;

        public EyeDetail(Func<float> get, Action<float> set)
        {
            _get = get;
            _set = set;
        }

        /// <summary>
        /// The game's field without a zoom, from the camera's own now, the game's setting for it (0 where the profile reads none) and
        /// what it was on the flat screen last. That one is not learnt inside a headset, so it only counts under a zoom.
        /// </summary>
        public static double GameField(double camera, double setting, double learnt, bool aiming) =>
            setting > 0 ? setting : aiming ? Math.Max(camera, learnt) : camera;

        /// <summary>Until GiveBack. Both are vertical, in degrees: GameField's, and an eye's.</summary>
        public void Hold(double gameField, double eyeField)
        {
            GiveBack();
            _was = _get();
            // An eye that sees less than the game's camera takes nothing for further off than the game does.
            _ours = (float)(_was * Math.Max(1.0, Math.Tan(eyeField * HalfDegToRad) / Math.Tan(gameField * HalfDegToRad)));
            _set(_ours);
            _held = true;
        }

        /// <summary>A value that the game has set meanwhile stays.</summary>
        public void GiveBack()
        {
            if (!_held) return;
            _held = false;
            if (_get() == _ours) _set(_was);
        }
    }
}
