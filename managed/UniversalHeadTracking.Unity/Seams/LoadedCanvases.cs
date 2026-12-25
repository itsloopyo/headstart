// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>Every canvas the game has loaded, as of the last time it was looked for.</summary>
    internal sealed class LoadedCanvases
    {
        private const float LookSeconds = 1f;

        private readonly List<Canvas> _all = new List<Canvas>();
        private float _nextLook;

        public List<Canvas> Now()
        {
            if (Time.unscaledTime < _nextLook) return _all;
            _nextLook = Time.unscaledTime + LookSeconds;
            _all.Clear();
            _all.AddRange(Resources.FindObjectsOfTypeAll<Canvas>());
            return _all;
        }
    }
}
