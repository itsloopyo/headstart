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
    /// "path := value" sets a field and "path.Method(@path; value)" hands a method what is at a path.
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
            string[] lines;
            try
            {
                lines = File.ReadAllLines(_file);
                File.Delete(_file);
            }
            catch (IOException)
            {
                // Someone else has it open still: a virus scanner does as soon as it is there.
                return;
            }
            foreach (string line in lines)
            {
                if (line.Trim().Length == 0) continue;
                string answer;
                try
                {
                    int set = line.IndexOf(" := ", StringComparison.Ordinal);
                    if (set < 0 && line.IndexOf("(@", StringComparison.Ordinal) >= 0)
                    {
                        answer = Said(Call(line.Trim()));
                    }
                    else
                    {
                        if (set >= 0) Set(line.Substring(0, set).Trim(), line.Substring(set + 4).Trim());
                        PathValue v = MemberPath.Parse((set >= 0 ? line.Substring(0, set) : line).Trim()).Evaluate(_roots, _types);
                        answer = v.Ok ? Said(v.Value) : v.Detail;
                    }
                }
                catch (Exception e)
                {
                    answer = e.ToString();
                }
                Log.Line("dev: " + line.Trim() + " -> " + answer);
            }
        }

        private static string Said(object value) => value == null ? "null" : value.GetType().FullName + " " + value;

        // "path.Method(@path; value)": a call that is given what is at a path. The values are as Set has them.
        private object Call(string line)
        {
            int open = line.IndexOf("(@", StringComparison.Ordinal), at = line.LastIndexOf('.', open);
            string name = line.Substring(at + 1, open - at - 1);
            string[] given = line.Substring(open + 1, line.Length - open - 2).Split(';');
            Type named = _types.Find(line.Substring(0, at));
            object owner = named != null ? null : MemberPath.Parse(line.Substring(0, at)).Evaluate(_roots, _types).Value;
            if (named == null && owner == null) throw new InvalidOperationException(line.Substring(0, at) + " is null or missing");
            BindingFlags flags = (named != null ? BindingFlags.Static : BindingFlags.Instance) | BindingFlags.Public | BindingFlags.NonPublic;
            foreach (MethodInfo m in (named ?? owner.GetType()).GetMethods(flags))
            {
                ParameterInfo[] wants = m.GetParameters();
                if (m.Name != name || wants.Length != given.Length) continue;
                var args = new object[wants.Length];
                for (int i = 0; i < args.Length; i++) args[i] = ValueFor(wants[i].ParameterType, given[i].Trim());
                return m.Invoke(owner, args);
            }
            throw new MissingMethodException((named ?? owner.GetType()).FullName, name);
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
                own.SetValue(null, ValueFor(own.FieldType, value));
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
            field.SetValue(owner, ValueFor(field.FieldType, value));
        }

        private object ValueFor(Type type, string value) =>
            value.StartsWith("@", StringComparison.Ordinal) ? MemberPath.Parse(value.Substring(1)).Evaluate(_roots, _types).Value
            : type.IsEnum ? Enum.Parse(type, value)
            : Convert.ChangeType(value, type, CultureInfo.InvariantCulture);
    }
}
#endif
