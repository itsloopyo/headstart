// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#if UHT_DEV_INPUT
using System;
using System.IO;
using UniversalHeadTracking.Unity.Profiles;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// Dev builds only: each line of UniversalHeadTracking.calls.txt beside the settings file is a
    /// profile path, evaluated on the game's thread with its answer logged, and the file is deleted.
    /// A test gets past a menu its scripted input does not reach this way.
    /// </summary>
    internal sealed class DevCalls
    {
        private readonly string _file;
        private readonly IPathRoots _roots;
        private readonly TypeIndex _types;
        private int _lookedAt;

        public DevCalls(string folder, IPathRoots roots, TypeIndex types)
        {
            _file = Path.Combine(folder, "UniversalHeadTracking.calls.txt");
            _roots = roots;
            _types = types;
        }

        public void Run()
        {
            if (Environment.TickCount - _lookedAt < 250) return;
            _lookedAt = Environment.TickCount;
            if (!File.Exists(_file)) return;
            string[] lines = File.ReadAllLines(_file);
            File.Delete(_file);
            foreach (string line in lines)
            {
                if (line.Trim().Length == 0) continue;
                string answer;
                try
                {
                    PathValue v = MemberPath.Parse(line.Trim()).Evaluate(_roots, _types);
                    answer = !v.Ok ? v.Detail : v.Value == null ? "null" : v.Value.GetType().FullName + " " + v.Value;
                }
                catch (Exception e)
                {
                    answer = e.ToString();
                }
                Log.Line("dev: " + line.Trim() + " -> " + answer);
            }
        }
    }
}
#endif
