// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#if UHT_DEV_INPUT
using System;
using System.Globalization;
using System.IO;
using System.Reflection;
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
                    int set = line.IndexOf(" := ", StringComparison.Ordinal);
                    if (set >= 0) Set(line.Substring(0, set).Trim(), line.Substring(set + 4).Trim());
                    PathValue v = MemberPath.Parse((set >= 0 ? line.Substring(0, set) : line).Trim()).Evaluate(_roots, _types);
                    answer = !v.Ok ? v.Detail : v.Value == null ? "null" : v.Value.GetType().FullName + " " + v.Value;
                }
                catch (Exception e)
                {
                    answer = e.ToString();
                }
                Log.Line("dev: " + line.Trim() + " -> " + answer);
            }
        }

        // "path.field := value", for a field of any access: a number, true, false, an enum's name, text, or "@path" for what
        // is at that path. "Type.field" is a static one.
        private void Set(string path, string value)
        {
            int at = path.LastIndexOf('.');
            Type named = _types.Find(path.Substring(0, at));
            if (named != null)
            {
                FieldInfo own = named.GetField(path.Substring(at + 1), BindingFlags.Static | BindingFlags.Public | BindingFlags.NonPublic) ?? throw new MissingFieldException(named.FullName, path.Substring(at + 1));
                own.SetValue(null, ValueFor(own, value));
                return;
            }
            object owner = MemberPath.Parse(path.Substring(0, at)).Evaluate(_roots, _types).Value;
            if (owner == null) throw new InvalidOperationException(path.Substring(0, at) + " is null or missing");
            FieldInfo field = null;
            for (Type t = owner.GetType(); t != null && field == null; t = t.BaseType)
            {
                field = t.GetField(path.Substring(at + 1), BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly);
            }
            if (field == null) throw new MissingFieldException(owner.GetType().FullName, path.Substring(at + 1));
            field.SetValue(owner, ValueFor(field, value));
        }

        private object ValueFor(FieldInfo field, string value) =>
            value.StartsWith("@", StringComparison.Ordinal) ? MemberPath.Parse(value.Substring(1)).Evaluate(_roots, _types).Value
            : field.FieldType.IsEnum ? Enum.Parse(field.FieldType, value)
            : Convert.ChangeType(value, field.FieldType, CultureInfo.InvariantCulture);
    }
}
#endif
