// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// A second set of some fields of an object of the game's, for code that keeps in them what it goes on from the next
    /// time it runs. The set starts out with nothing in it, as the fields of a new object that has run no code, or goes on
    /// from the numbers and matrices that are in the fields now, with none of the objects.
    /// </summary>
    internal sealed class OwnFields
    {
        private readonly List<FieldInfo> _fields;
        private readonly object[] _values;
        private readonly List<FieldInfo> _restart;
        private readonly object[] _madeWith;

        /// <summary>What has the fields.</summary>
        public object On { get; }

        /// <summary>The fields have the second set, and this holds the object's own.</summary>
        public bool Put { get; private set; }

        /// <param name="restart">Fields that the game puts another object in when it starts again from nothing.</param>
        public OwnFields(object on, List<FieldInfo> fields, bool fromNow = false, List<FieldInfo> restart = null)
        {
            On = on;
            _fields = fields;
            _values = new object[fields.Count];
            for (int i = 0; i < _values.Length; i++)
            {
                if (fields[i].FieldType.IsValueType) _values[i] = fromNow ? fields[i].GetValue(on) : Activator.CreateInstance(fields[i].FieldType);
            }
            _restart = restart ?? new List<FieldInfo>();
            _madeWith = _restart.ConvertAll(f => f.GetValue(on)).ToArray();
        }

        /// <summary>The game has started again since this set was made.</summary>
        public bool Outdated
        {
            get
            {
                for (int i = 0; i < _madeWith.Length; i++)
                {
                    if (!ReferenceEquals(_restart[i].GetValue(On), _madeWith[i])) return true;
                }
                return false;
            }
        }

        /// <summary>Puts the second set in the fields, or the object's own back.</summary>
        public void Swap()
        {
            for (int i = 0; i < _values.Length; i++)
            {
                object was = _fields[i].GetValue(On);
                _fields[i].SetValue(On, _values[i]);
                _values[i] = was;
            }
            Put = !Put;
        }

        /// <summary>What the second set holds while it is not in the fields.</summary>
        public IEnumerable<object> Values => _values;

        /// <summary>
        /// "Type", or "Type.field" and on from there: the type that has the fields, with the one it starts from and the
        /// fields that lead on from that one. Null if there is no such type or field, or a struct on the way, which is only ever read as a copy.
        /// </summary>
        public static Type Holder(string path, Func<string, Type> find, List<FieldInfo> into, out Type from)
        {
            string[] parts = path.Split('.');
            for (int n = parts.Length; n > 0; n--)
            {
                from = find(string.Join(".", parts, 0, n));
                if (from == null) continue;
                Type at = from;
                for (int i = n; i < parts.Length; i++)
                {
                    FieldInfo f = Find(at, parts[i]);
                    if (f == null || f.FieldType.IsValueType) return null;
                    into.Add(f);
                    at = f.FieldType;
                }
                return at;
            }
            from = null;
            return null;
        }

        /// <summary>An instance field of the type or of one it derives from, private ones too, or null.</summary>
        public static FieldInfo Find(Type type, string name)
        {
            for (; type != null; type = type.BaseType)
            {
                FieldInfo f = type.GetField(name, BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly);
                if (f != null) return f;
            }
            return null;
        }
    }
}
