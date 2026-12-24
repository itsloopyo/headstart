// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// A setting of the game's that has a value of ours for a while. A value the game or the player has given it
    /// meanwhile stays.
    /// </summary>
    internal sealed class HeldSetting
    {
        private readonly Func<int> _get;
        private readonly Action<int> _set;
        private readonly int _ours;
        private int _was;
        private bool _held;

        public HeldSetting(int ours, Func<int> get, Action<int> set)
        {
            _ours = ours;
            _get = get;
            _set = set;
        }

        public void Hold()
        {
            GiveBack();
            _was = _get();
            _set(_ours);
            _held = true;
        }

        public void GiveBack()
        {
            if (!_held) return;
            _held = false;
            if (_get() == _ours) _set(_was);
        }
    }
}
