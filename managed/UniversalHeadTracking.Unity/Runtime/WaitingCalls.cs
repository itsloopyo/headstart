// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// Calls the game has made that are to run for each eye, kept until the eyes are drawn. One that was kept runs at
    /// least once, eyes or not: the game does not make it again in that frame.
    /// </summary>
    internal sealed class WaitingCalls<T>
    {
        private readonly List<T> _kept = new List<T>();
        // How many of them have run.
        private int _ran;
        private bool _running;

        /// <summary>Set for as long as calls are kept.</summary>
        public bool Wait;

        /// <summary>Whether the call is kept. One that a kept call makes is not: it belongs to what that runs for.</summary>
        public bool Keep(T call)
        {
            if (!Wait || _running) return false;
            _kept.Add(call);
            return true;
        }

        /// <summary>Runs them all, for one eye.</summary>
        public void Run(Action<T> call) => Run(call, 0);

        /// <summary>Runs those that have not, and forgets them all.</summary>
        public void Finish(Action<T> call)
        {
            try
            {
                Run(call, _ran);
            }
            finally
            {
                _kept.Clear();
                _ran = 0;
            }
        }

        private void Run(Action<T> call, int from)
        {
            _running = true;
            try
            {
                for (int i = from; i < _kept.Count; i++) call(_kept[i]);
                _ran = _kept.Count;
            }
            finally
            {
                _running = false;
            }
        }
    }
}
