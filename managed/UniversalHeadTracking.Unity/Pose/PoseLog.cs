// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;

namespace UniversalHeadTracking.Unity.Pose
{
    /// <summary>
    /// When the drawn pose is worth a log line, by native/common's PoseApplier rule: once it has
    /// moved more than <see cref="Degrees"/> or <see cref="Metres"/> from the pose last logged and
    /// then stayed within that of where it stopped for <see cref="SettledSeconds"/>. A head held
    /// still is logged; a head that keeps moving is not logged every half second all session. A
    /// release build logs it at most once every <see cref="ReleaseGapSeconds"/>.
    /// </summary>
    internal sealed class PoseLog
    {
        public const float Degrees = 2f;
        public const float Metres = 0.02f;
        public const float SettledSeconds = 0.5f;
        public const float ReleaseGapSeconds = 60f;

        private readonly float _gap = Log.DevBuild ? 0f : ReleaseGapSeconds;
        private HeadPose _logged, _settled;
        private float _settledAt, _loggedAt;
        private bool _seen, _any;

        public bool ShouldLog(HeadPose h, float now)
        {
            if (!_seen || Moved(h, _settled))
            {
                _seen = true;
                _settled = h;
                _settledAt = now;
            }
            if ((_any && (!Moved(h, _logged) || now - _loggedAt < _gap)) || now - _settledAt < SettledSeconds) return false;
            _any = true;
            _logged = h;
            _loggedAt = now;
            return true;
        }

        private static bool Moved(HeadPose a, HeadPose b) =>
            Math.Abs(a.Yaw - b.Yaw) > Degrees || Math.Abs(a.Pitch - b.Pitch) > Degrees || Math.Abs(a.Roll - b.Roll) > Degrees ||
            Math.Abs(a.X - b.X) > Metres || Math.Abs(a.Y - b.Y) > Metres || Math.Abs(a.Z - b.Z) > Metres;
    }
}
