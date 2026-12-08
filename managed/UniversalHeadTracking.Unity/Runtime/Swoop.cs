// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// The first-person swoop: the camera's flight between the game's camera and the eye when
    /// the player switches first person on or off. The flight is native/common's swoop.h, the
    /// one every backend flies (its duration and easing in one place), stepped through
    /// native/unity's internal call with one flight per local player.
    /// </summary>
    internal sealed class Swoop
    {
        // uht::flight::Flight::View and ::Way.
        public enum View { Drawn = 0, SwitchedOff = 1, Held = 2 }
        public enum Way { None = 0, In = 1, Out = 2 }

        [StructLayout(LayoutKind.Sequential)]
        private struct Flown
        {
            public Vector3 Position;
            public Quaternion Rotation;
            public float Fov;
        }

        private static readonly double TicksPerMs = System.Diagnostics.Stopwatch.Frequency / 1000.0;

        private readonly int _player;
        private Way _going;

        /// <param name="player">The local player, 0 to 3, whose flight this is.</param>
        public Swoop(int player)
        {
            if (player < 0 || player > 3) throw new ArgumentOutOfRangeException(nameof(player), player, "the swoop has a flight for players 0 to 3");
            _player = player;
        }

        /// <summary>
        /// Once a frame: `game` is the game's camera, `eye` the first-person eye (read only when
        /// `view` is Drawn). True with the flown camera set while the camera is under way.
        /// </summary>
        public bool Step(View view, Vector3 gamePosition, Quaternion gameRotation, float gameFov,
                         Vector3 eyePosition, Quaternion eyeRotation, float eyeFov,
                         out Vector3 position, out Quaternion rotation, out float fov)
        {
            var game = new Flown { Position = gamePosition, Rotation = gameRotation, Fov = gameFov };
            var eye = new Flown { Position = eyePosition, Rotation = eyeRotation, Fov = eyeFov };
            double nowMs = System.Diagnostics.Stopwatch.GetTimestamp() / TicksPerMs;
            int answer = Step(_player, nowMs, (int)view, ref game, ref eye, out Flown flown, out int going);
            if (answer < 0) throw new InvalidOperationException("the native swoop refused player " + _player + " or view " + view);
            Way was = _going;
            _going = (Way)going;
            if (_going != was && _going != Way.None)
                Log.Line(_going == Way.In ? "first person: the camera flies in to the eye" : "first person: the camera flies out to the game's");
            position = flown.Position;
            rotation = flown.Rotation;
            fov = flown.Fov;
            return answer == 1;
        }

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern int Step(int player, double nowMs, int view, ref Flown game, ref Flown eye, out Flown flown, out int going);
    }
}
