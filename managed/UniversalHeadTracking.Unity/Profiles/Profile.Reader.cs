// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;

namespace UniversalHeadTracking.Unity.Profiles
{
    public sealed partial class Profile
    {
        /// <summary>Reads values with the file's name on every error.</summary>
        public sealed class Reader
        {
            private readonly string _source;

            public Reader(string source) { _source = source; }

            public void Fail(string message) => throw new ProfileException(_source, message);

            public void OnlyKeys(TomlTable t, string where, params string[] allowed)
            {
                foreach (string key in t.Keys)
                {
                    if (Array.IndexOf(allowed, key) < 0)
                        Fail(where + " has an unknown key '" + key + "' (known: " + string.Join(", ", allowed) + ")");
                }
            }

            public TomlTable Table(TomlTable t, string key)
            {
                object v = t[key];
                if (v == null) return null;
                if (!(v is TomlTable table)) Fail(key + " must be a table, [" + key + "]");
                return (TomlTable)v;
            }

            public List<TomlTable> TableArray(TomlTable t, string key)
            {
                var list = new List<TomlTable>();
                object v = t[key];
                if (v == null) return list;
                if (!(v is List<object> items)) Fail(key + " must be an array of tables, [[" + key + "]]");
                foreach (object item in (List<object>)v)
                {
                    if (!(item is TomlTable table)) Fail(key + " must be an array of tables, [[" + key + "]]");
                    list.Add((TomlTable)item);
                }
                return list;
            }

            public string String(TomlTable t, string key, string fallback)
            {
                object v = t[key];
                if (v == null) return fallback;
                if (!(v is string s)) Fail(key + " must be a string");
                return (string)v;
            }

            public bool Bool(TomlTable t, string key, bool fallback)
            {
                object v = t[key];
                if (v == null) return fallback;
                if (!(v is bool b)) Fail(key + " must be true or false");
                return (bool)v;
            }

            public double Number(TomlTable t, string key, double fallback)
            {
                object v = t[key];
                if (v == null) return fallback;
                if (v is long l) return l;
                if (v is double d) return d;
                Fail(key + " must be a number");
                return 0;
            }

            public List<string> Strings(TomlTable t, string key)
            {
                var list = new List<string>();
                object v = t[key];
                if (v == null) return list;
                if (!(v is List<object> items)) Fail(key + " must be an array of strings");
                foreach (object item in (List<object>)v)
                {
                    if (!(item is string s)) Fail(key + " must be an array of strings");
                    list.Add((string)item);
                }
                return list;
            }

            public MemberPath ParsePath(string text, string where)
            {
                try
                {
                    return MemberPath.Parse(text);
                }
                catch (FormatException e)
                {
                    Fail(where + ": " + e.Message);
                    return null;
                }
            }

            public MemberPath Path(TomlTable t, string key)
            {
                string s = String(t, key, null);
                return s == null ? null : ParsePath(s, key);
            }

            public List<MemberPath> Paths(TomlTable t, string key) =>
                Strings(t, key).ConvertAll(s => ParsePath(s, key));

            public List<MemberPath> PathOrPaths(TomlTable t, string key)
            {
                if (t[key] is string one) return new List<MemberPath> { ParsePath(one, key) };
                return Paths(t, key);
            }
        }
    }
}
