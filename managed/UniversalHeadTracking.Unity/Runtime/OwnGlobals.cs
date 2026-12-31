// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// A second set of some values that the game leaves with all shaders and reads again in its next picture. One that
    /// the second set does not have yet, or no longer, is the game's.
    /// </summary>
    internal sealed class OwnGlobals
    {
        private const int Enough = 100;

        private readonly List<string> _names;
        private readonly Func<string, object> _get;
        private readonly Action<string, object> _set;
        private readonly Func<object, bool> _gone;
        private readonly object[] _second;
        private readonly object[] _games;
        private readonly Action<string> _neverThere;
        // How often what sets it has drawn without it, or -1 once it was there or that was said.
        private readonly int[] _without;

        /// <summary>The second set is with the shaders, and this holds the game's.</summary>
        public bool Put { get; private set; }

        public OwnGlobals(List<string> names, Func<string, object> get, Action<string, object> set, Func<object, bool> gone, Action<string> neverThere)
        {
            _names = names;
            _get = get;
            _set = set;
            _gone = gone;
            _neverThere = neverThere;
            _without = new int[names.Count];
            _second = new object[names.Count];
            _games = new object[names.Count];
        }

        public void Take()
        {
            for (int i = 0; i < _second.Length; i++)
            {
                _games[i] = _get(_names[i]);
                if (!_gone(_second[i])) _set(_names[i], _second[i]);
            }
            Put = true;
        }

        /// <param name="drew">What sets these has drawn since they were taken.</param>
        public void GiveBack(bool drew)
        {
            if (!Put) return;
            for (int i = 0; i < _second.Length; i++)
            {
                object now = _get(_names[i]);
                if (!_gone(now)) _without[i] = -1;
                else if (drew && _without[i] >= 0 && ++_without[i] == Enough)
                {
                    _without[i] = -1;
                    _neverThere(_names[i]);
                }
                // Nothing was drawn into one of its own.
                if (!ReferenceEquals(now, _games[i])) _second[i] = now;
                _set(_names[i], _games[i]);
                _games[i] = null;
            }
            Put = false;
        }

        public void Clear() => Array.Clear(_second, 0, _second.Length);
    }
}
