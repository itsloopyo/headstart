// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;

namespace UniversalHeadTracking.Unity.Pose
{
    /// <summary>
    /// One view's GameFov, native/common/src/game_fov.h's FovOverride: the player's field of view
    /// in vertical degrees ([View] GameFov, 0 for the game's own) put on a camera whose own FOV is
    /// the game's, keeping every zoomed view's tangent ratio to the game's un-zoomed FOV, so a 2x
    /// scope stays 2x and zoom compensation's factor is the same as at the game's own FOV. Unity's
    /// Camera.fieldOfView is vertical, so no aspect comes into it.
    /// </summary>
    public sealed class FovOverride
    {
        private const double HalfDegToRad = Math.PI / 360.0;

        private readonly ZoomReference _reference = new ZoomReference();
        private readonly string _what;
        private readonly string _keep;
        private double _own;
        private double _share;
        private double _loggedTarget = -1;
        private double _loggedBase = -1;
        private bool _loggedUnread;

        public Action<string> Log = _ => { };

        /// <summary>The game's FOV setting in vertical degrees, read this frame; 0 when it did not read.</summary>
        public double Base;

        /// <summary>
        /// A first person drawn at its own fixed FOV (vertical degrees, 0 for none) and how far the
        /// view is at it (0 at the game camera, 1 at the eye, between in a swoop), as
        /// native/common/src/game_fov.h's SetOwn: kept out of the reference, and the un-zoomed FOV
        /// GameFov replaces eased from the game's to it on the tangent by the share.
        /// </summary>
        public void SetOwn(double ownDeg, double share)
        {
            _own = ownDeg;
            _share = share < 0 ? 0 : share > 1 ? 1 : share;
        }

        /// <summary>
        /// `keep` is the profile's [view] keep_game_fov: why the game's own FOV is drawn whatever
        /// GameFov says, null or empty to let GameFov apply. Kept, Draw still learns the un-zoomed
        /// FOV (LastBase) and returns the game's own, so zoom compensation runs against it as before.
        /// </summary>
        public FovOverride(string what, string keep)
        {
            _what = what;
            _keep = keep;
        }

        /// <summary>The last Draw's un-zoomed FOV; 0 before one is known.</summary>
        public double LastBase { get; private set; }

        /// <summary>
        /// The tangent ratio of `gameDeg` to `baseDeg` kept at the player's `targetDeg`, all
        /// vertical. A target of 0, or a game or base value that is not an angle under 180, gives
        /// `gameDeg` back. Under 179.
        /// </summary>
        public static double Rescale(double gameDeg, double baseDeg, double targetDeg)
        {
            bool Angle(double d) => !double.IsNaN(d) && !double.IsInfinity(d) && d > 0 && d < 180;
            if (!(targetDeg > 0) || !Angle(gameDeg) || !Angle(baseDeg)) return gameDeg;
            double k = Math.Tan(targetDeg * HalfDegToRad) / Math.Tan(baseDeg * HalfDegToRad);
            double outDeg = Math.Atan(Math.Tan(gameDeg * HalfDegToRad) * k) / HalfDegToRad;
            return outDeg < 179.0 ? outDeg : 179.0;
        }

        // The un-zoomed FOV GameFov stands in for this frame, 0 while none is known.
        private double UnzoomedBase(double gameDeg, bool read, bool own)
        {
            double learnt = _reference.Base();
            double baseDeg = Base > 0 ? Base : learnt > 0 ? learnt : read && !own ? gameDeg : 0;
            if (!own) return baseDeg;
            // With no game base known yet, first person's own FOV is the one there is.
            double from = Math.Tan((baseDeg > 0 ? baseDeg : _own) * HalfDegToRad);
            return Math.Atan(from + _share * (Math.Tan(_own * HalfDegToRad) - from)) / HalfDegToRad;
        }

        /// <summary>
        /// The FOV to draw this frame for the game's own `gameDeg` and the player's `targetDeg`.
        /// `aiming` keeps a scope out of the reference, which counts `seconds` per call.
        /// </summary>
        public double Draw(double gameDeg, double targetDeg, bool aiming, double seconds)
        {
            bool read = !double.IsNaN(gameDeg) && gameDeg > 0 && gameDeg < 180;
            bool own = _own > 0 && _own < 180 && _share > 0;
            if (read && !aiming && !own) _reference.Add(gameDeg, seconds);
            double baseDeg = UnzoomedBase(gameDeg, read, own);
            LastBase = baseDeg;
            if (!string.IsNullOrEmpty(_keep))
            {
                if (_loggedTarget != targetDeg)
                {
                    _loggedTarget = targetDeg;
                    Log("fov: " + _what + " at the game's own field of view whatever GameFov says (" + targetDeg.ToString("0.0") +
                        "): the profile keeps it: " + _keep);
                }
                return gameDeg;
            }
            if (!(targetDeg > 0))
            {
                if (_loggedTarget != 0)
                {
                    _loggedTarget = 0;
                    Log("fov: " + _what + " at the game's own field of view");
                }
                return gameDeg;
            }
            if (!read || !(baseDeg > 0))
            {
                if (!_loggedUnread)
                {
                    _loggedUnread = true;
                    Log("fov: GameFov " + targetDeg.ToString("0.0") + " not applied to " + _what + ": " +
                        (!read ? "the game's FOV did not read" : "no un-zoomed FOV known yet"));
                }
                return gameDeg;
            }
            _loggedUnread = false;
            // Not logged mid-flight, where the base moves every frame.
            if ((!own || _share >= 1) && (targetDeg != _loggedTarget || Math.Abs(baseDeg - _loggedBase) > ZoomReference.BinDeg))
            {
                _loggedTarget = targetDeg;
                _loggedBase = baseDeg;
                Log("fov: " + _what + " at GameFov " + targetDeg.ToString("0.0") + " vertical for the game's own " + baseDeg.ToString("0.0") +
                    " (" + (own ? "first person's own" : Base > 0 ? "its setting" : "the FOV drawn at longest") + "); zoomed views keep their ratio");
            }
            return Rescale(gameDeg, baseDeg, targetDeg);
        }
    }
}
