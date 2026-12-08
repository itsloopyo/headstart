// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using CameraUnlock.Core.Ads;
using CameraUnlock.Core.Processing;

namespace UniversalHeadTracking.Unity.Pose
{
    /// <summary>A head pose: degrees (yaw right, pitch up, roll), metres (x right, y up, z forward).</summary>
    public struct HeadPose
    {
        public float Yaw, Pitch, Roll;
        public float X, Y, Z;

        public static HeadPose Scaled(HeadPose p, float k) =>
            new HeadPose { Yaw = p.Yaw * k, Pitch = p.Pitch * k, Roll = p.Roll * k, X = p.X * k, Y = p.Y * k, Z = p.Z * k };

        public bool IsZero => Yaw == 0 && Pitch == 0 && Roll == 0 && X == 0 && Y == 0 && Z == 0;
    }

    /// <summary>
    /// What happens to the tracker's pose between the session and the camera, the same steps
    /// in the same order as native/unreal's PoseApplier: the 400 ms ease on and off as gates
    /// open and close, the sights fade, zoom compensation against the game's FOV setting or the
    /// FOV drawn at longest. Engine-free, so it is tested without a game.
    /// </summary>
    public sealed class PoseShaper
    {
        public const double EaseMs = 400.0;

        private const double HalfDegToRad = System.Math.PI / 360.0;
        // How far the zoom factor moves before it is logged again.
        private const float ZoomLogStep = 0.1f;

        private double _sinceOpenMs = -1;
        private double _sinceClosedMs = -1;
        // The ease on's share of the last open frame, which the ease off scales down from.
        private float _entryShare;
        private HeadPose _lastApplied;
        private readonly AdsFade _leanFade = new AdsFade();
        private readonly AdsFade _turnFade = new AdsFade();
        private readonly AdsFade _sightsFade = new AdsFade();
        private readonly ZoomReference _zoomReference = new ZoomReference();
        private bool _loggedAiming;
        private float _loggedZoom = 1f;

        public bool Zoom = true;
        /// <summary>The game's own FOV setting in degrees, or 0 to use the FOV drawn at longest.</summary>
        public double ZoomBase;
        /// <summary>
        /// This frame's FOV is a fixed [first_person] fov, not the game camera's: it does not
        /// zoom, so the pose is not scaled for it, and it is not taken into the FOV drawn at
        /// longest, which stays the game camera's.
        /// </summary>
        public bool OwnFov;
        /// <summary>
        /// This frame's FOV is the swoop's, eased between the game camera's and first person's:
        /// the pose is scaled for it as for any FOV, so the response eases with the flight, but it
        /// is not taken into the FOV drawn at longest.
        /// </summary>
        public bool Flown;
        /// <summary>
        /// While Flown, how far the swoop's FOV is from the game camera's (0) to a [first_person]
        /// fov's (1); the zoom scale goes to first person's full scale with it, as native's
        /// PoseApplier::ScaleForZoom does, so the landing at the eye does not jump.
        /// </summary>
        public double FlownShare;
        /// <summary>The profile tells when the player aims ([ads]), so the aim mode applies.</summary>
        public bool Aims;
        public AimMode AimMode = AimMode.SightsLocked;
        /// <summary>
        /// Sights locked hands the lean to a rig that carries the eye and the weapon (a module's)
        /// rather than easing it out, as native/common's PoseApplier::SetAdsRig.
        /// </summary>
        public bool AdsRig;
        /// <summary>How opaque the free look aim marker is drawn this frame.</summary>
        public float MarkerOpacity { get; private set; }
        public Action<string> Log = _ => { };

        public static float Ease(double elapsedMs)
        {
            if (elapsedMs >= EaseMs) return 1f;
            float t = (float)(elapsedMs / EaseMs);
            return t * t * (3f - 2f * t);
        }

        /// <summary>How far into the ease on `share` is reached: the inverse of Ease, as native/common's pose::EntryEaseMsAt.</summary>
        public static double EaseMsAt(float share)
        {
            if (share <= 0f) return 0;
            if (share >= 1f) return EaseMs;
            return EaseMs * (0.5 - System.Math.Sin(System.Math.Asin(1.0 - 2.0 * share) / 3.0));
        }

        /// <summary>
        /// The pose to draw this frame, and whether to draw one at all: false once a closed gate
        /// has eased the view all the way back. `fovDeg` is the view's vertical FOV.
        /// </summary>
        public bool Shape(ref HeadPose head, bool open, bool aiming, double fovDeg, double dtSeconds, ulong nowMs)
        {
            double dtMs = dtSeconds * 1000.0;
            if (!open) return EaseOff(ref head, dtMs);
            if (_sinceOpenMs < 0)
            {
                // A gate that opens while the view still eases off carries on from where it is.
                float left = _sinceClosedMs < 0 ? 0f : _entryShare * (1f - Ease(_sinceClosedMs + dtMs));
                _sinceOpenMs = EaseMsAt(left);
            }
            else
            {
                _sinceOpenMs += dtMs;
            }
            _sinceClosedMs = -1;
            _entryShare = Ease(_sinceOpenMs);
            head = HeadPose.Scaled(head, _entryShare);

            bool up = Aims && aiming;
            MarkerOpacity = 0;
            if (Aims) FadeForSights(ref head, up, nowMs);
            // Time with the sights up is not the player's setting.
            if (!up && !OwnFov && !Flown) _zoomReference.Add(fovDeg, dtSeconds);
            CompensateZoom(ref head, fovDeg);
            _lastApplied = head;
            return true;
        }

        private bool EaseOff(ref HeadPose head, double dtMs)
        {
            _sinceOpenMs = -1;
            _sinceClosedMs = _sinceClosedMs < 0 ? 0 : _sinceClosedMs + dtMs;
            if (_sinceClosedMs < EaseMs)
            {
                head = HeadPose.Scaled(_lastApplied, 1f - Ease(_sinceClosedMs));
                return true;
            }
            _leanFade.Reset();
            _turnFade.Reset();
            _sightsFade.Reset();
            MarkerOpacity = 0;
            _lastApplied = default(HeadPose);
            return false;
        }

        // After native/common's PoseApplier.
        private void FadeForSights(ref HeadPose head, bool up, ulong nowMs)
        {
            if (up != _loggedAiming)
            {
                _loggedAiming = up;
                string what = AimMode == AimMode.StockSights ? "the turn and the lean ease"
                    : AimModes.IsFreeLook(AimMode) ? "the lean stays"
                    : AdsRig ? "the lean across the view goes to the eye and weapon together"
                    : "the lean eases";
                Log("ads: sights " + (up ? "up" : "down") + " (" + AimModes.Label(AimMode) + "), " + what +
                    (AimModes.IsFreeLook(AimMode) ? "" : up ? " out" : " back in"));
            }
            // A press of the aim key mid-aim rides these fades as the aim button does.
            float lean = _leanFade.Update(up && !AimModes.IsFreeLook(AimMode) && !AdsRig, nowMs);
            float turn = _turnFade.Update(AimModes.StockSightsEngaged(AimMode, up), nowMs);
            MarkerOpacity = AimModes.MarkerOpacity(AimMode, 1f - _sightsFade.Update(up, nowMs));
            head.X *= lean * turn;
            head.Y *= lean * turn;
            head.Z *= lean * turn;
            head.Yaw *= turn;
            head.Pitch *= turn;
        }

        private void CompensateZoom(ref HeadPose head, double fovDeg)
        {
            double zoomBase = ZoomBase > 0 ? ZoomBase : _zoomReference.Base();
            // A FOV wider than the reference (a car's speed widening) keeps the pose at full
            // scale, so the view never turns further than the head.
            if (!Zoom || OwnFov || !(fovDeg > 0) || !(zoomBase > 0) || !(zoomBase - fovDeg > ZoomReference.BinDeg))
            {
                LogFullScale(fovDeg, zoomBase);
                return;
            }
            float factor = (float)(System.Math.Tan(fovDeg * HalfDegToRad) / System.Math.Tan(zoomBase * HalfDegToRad));
            if (Flown) factor += (1f - factor) * (float)FlownShare;
            head.Yaw = ZoomCompensation.ScaleAngleForZoom(head.Yaw, factor);
            head.Pitch = ZoomCompensation.ScaleAngleForZoom(head.Pitch, factor);
            // z is the lean along the view, which moves nothing across the frame, and
            // roll turns the picture by the same angle at any FOV; neither scales.
            head.X *= factor;
            head.Y *= factor;
            if (System.Math.Abs(factor - _loggedZoom) > ZoomLogStep)
            {
                _loggedZoom = factor;
                Log("zoom: drawn at " + fovDeg.ToString("0.0") + " degrees against " + zoomBase.ToString("0.0") + " (" +
                    (ZoomBase > 0 ? "the game's setting" : "the FOV drawn at longest") + "), the head pose scaled by " + factor.ToString("0.00"));
            }
        }

        private void LogFullScale(double fovDeg, double zoomBase)
        {
            if (_loggedZoom == 1f) return;
            _loggedZoom = 1f;
            if (!Zoom) Log("zoom: compensation off, the head pose at full scale");
            else if (OwnFov) Log("zoom: drawn at " + fovDeg.ToString("0.0") + " degrees, first person's own, the head pose at full scale");
            else if (!(fovDeg > 0)) Log("zoom: no FOV read, the head pose at full scale");
            else if (!(zoomBase > 0)) Log("zoom: no reference FOV yet, the head pose at full scale");
            else Log("zoom: drawn at " + fovDeg.ToString("0.0") + " degrees against " + zoomBase.ToString("0.0") + ", not narrower, the head pose at full scale");
        }
    }

    /// <summary>
    /// The FOV the view has been drawn at for longest, native/unreal's zoom_reference.h: a sprint
    /// or a scope changes the FOV for a while and is outweighed by time at the player's setting.
    /// Old time fades with a two-minute half-life, so a changed setting is taken up in play.
    /// </summary>
    public sealed class ZoomReference
    {
        public const double HalfLifeSeconds = 120.0;
        public const double BinDeg = 0.25;

        // A bin whose time has faded below this is dropped.
        private const double ForgottenSeconds = 1e-3;

        private readonly Dictionary<long, double> _time = new Dictionary<long, double>();
        private readonly List<long> _keys = new List<long>();
        private readonly List<long> _drop = new List<long>();

        public void Add(double fovDeg, double seconds)
        {
            if (!(fovDeg > 0) || !(seconds > 0)) return;
            double keep = System.Math.Pow(2.0, -seconds / HalfLifeSeconds);
            _drop.Clear();
            _keys.Clear();
            foreach (long k in _time.Keys) _keys.Add(k);
            foreach (long k in _keys)
            {
                double t = _time[k] * keep;
                if (t < ForgottenSeconds) _drop.Add(k);
                else _time[k] = t;
            }
            foreach (long k in _drop) _time.Remove(k);
            long bin = (long)System.Math.Round(fovDeg / BinDeg);
            _time.TryGetValue(bin, out double have);
            _time[bin] = have + seconds;
        }

        public double Base()
        {
            long best = 0;
            double most = 0;
            foreach (KeyValuePair<long, double> kv in _time)
            {
                if (kv.Value > most)
                {
                    most = kv.Value;
                    best = kv.Key;
                }
            }
            return best * BinDeg;
        }
    }
}
