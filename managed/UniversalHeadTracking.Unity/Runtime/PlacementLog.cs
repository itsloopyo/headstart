// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// When the place the aim wrote a crosshair element to is worth a log line: the first write, then
    /// at most once every <see cref="GapSeconds"/>, and only once the offset has moved more than
    /// <see cref="MinMove"/> on either axis from the one last logged.
    /// </summary>
    internal sealed class PlacementLog
    {
        public const float GapSeconds = 1f;
        public const float MinMove = 4f;

        private float _x, _y, _at;
        private bool _any;

        public bool ShouldLog(float x, float y, float now)
        {
            if (_any && (now - _at < GapSeconds || (Math.Abs(x - _x) <= MinMove && Math.Abs(y - _y) <= MinMove))) return false;
            _any = true;
            _x = x;
            _y = y;
            _at = now;
            return true;
        }
    }
}
