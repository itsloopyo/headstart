// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using System.Text;
using System.Threading;

namespace UniversalHeadTracking.Unity.Profiles
{
    /// <summary>
    /// Loaded types by full and simple name, and member lookups cached by type. Rebuilt when
    /// the domain's assembly count changes, looked at after each assembly load and at least
    /// every half second, so a path to a type in an assembly loaded later starts reading once
    /// it is there.
    /// </summary>
    public sealed class TypeIndex
    {
        private readonly Dictionary<string, Type> _byFullName = new Dictionary<string, Type>();
        private readonly Dictionary<string, List<Type>> _bySimpleName = new Dictionary<string, List<Type>>();
        private readonly Dictionary<MemberKey, MemberInfo> _members = new Dictionary<MemberKey, MemberInfo>(MemberKey.Comparer);
        private readonly Dictionary<string, MethodInfo> _methods = new Dictionary<string, MethodInfo>();
        private int _assemblyCount = -1;
        private int _seenLoads = -1;
        private int _nextListTick;

        private const string GameAssemblyPrefix = "Assembly-CSharp";

        // GetAssemblies builds a new array on every call, and Find runs for every find() root on
        // every frame, so the domain is listed again after an assembly has loaded. The timer
        // covers a load this handler never hears of: another AssemblyLoad handler that throws
        // ends the event before it reaches this one.
        private static int _loads;
        private const int ListAgainMs = 500;

        static TypeIndex()
        {
            AppDomain.CurrentDomain.AssemblyLoad += (sender, e) => Interlocked.Increment(ref _loads);
        }

        private struct MemberKey
        {
            public Type Type;
            public string Name;
            public BindingFlags Flags;

            public static readonly IEqualityComparer<MemberKey> Comparer = new KeyComparer();

            private sealed class KeyComparer : IEqualityComparer<MemberKey>
            {
                public bool Equals(MemberKey a, MemberKey b) => a.Type == b.Type && a.Flags == b.Flags && string.Equals(a.Name, b.Name);

                public int GetHashCode(MemberKey k) => (k.Type.GetHashCode() * 31 + k.Name.GetHashCode()) * 31 + (int)k.Flags;
            }
        }

        public Type Find(string name)
        {
            Refresh();
            if (_byFullName.TryGetValue(name, out Type t)) return t;
            if (name.IndexOf('.') >= 0 || !_bySimpleName.TryGetValue(name, out List<Type> list)) return null;
            if (list.Count == 1) return list[0];
            // Several types share the simple name: the game's own assembly decides.
            Type game = null;
            foreach (Type candidate in list)
            {
                if (!candidate.Assembly.GetName().Name.StartsWith(GameAssemblyPrefix, StringComparison.Ordinal)) continue;
                if (game != null) return null;
                game = candidate;
            }
            return game;
        }

        private void Refresh()
        {
            // Read before the listing, so a load that lands during it is listed at the next call.
            int loads = Interlocked.CompareExchange(ref _loads, 0, 0);
            int now = Environment.TickCount;
            if (loads == _seenLoads && unchecked(now - _nextListTick) < 0) return;
            _seenLoads = loads;
            _nextListTick = unchecked(now + ListAgainMs);
            Assembly[] assemblies = AppDomain.CurrentDomain.GetAssemblies();
            if (assemblies.Length == _assemblyCount) return;
            _assemblyCount = assemblies.Length;
            _byFullName.Clear();
            _bySimpleName.Clear();
            foreach (Assembly a in assemblies)
            {
                Type[] types;
                try
                {
                    types = a.GetTypes();
                }
                catch (ReflectionTypeLoadException e)
                {
                    // A game assembly that references something not shipped still has
                    // every type that did load; the rest are null here.
                    types = e.Types;
                }
                foreach (Type t in types)
                {
                    if (t == null) continue;
                    string full = t.FullName;
                    if (full == null) continue;
                    full = full.Replace('+', '.');
                    if (!_byFullName.ContainsKey(full)) _byFullName[full] = t;
                    if (!_bySimpleName.TryGetValue(t.Name, out List<Type> list)) _bySimpleName[t.Name] = list = new List<Type>();
                    list.Add(t);
                }
            }
        }

        public MemberInfo FieldOrProperty(Type type, string name, BindingFlags flags)
        {
            var key = new MemberKey { Type = type, Name = name, Flags = flags };
            if (_members.TryGetValue(key, out MemberInfo cached)) return cached;
            MemberInfo found = null;
            for (Type t = type; t != null && found == null; t = t.BaseType)
            {
                FieldInfo f = t.GetField(name, flags | BindingFlags.DeclaredOnly);
                if (f != null)
                {
                    found = f;
                    break;
                }
                foreach (PropertyInfo p in t.GetProperties(flags | BindingFlags.DeclaredOnly))
                {
                    if (p.Name == name && p.GetIndexParameters().Length == 0 && p.CanRead)
                    {
                        found = p;
                        break;
                    }
                }
            }
            _members[key] = found;
            return found;
        }

        public MethodInfo Method(Type type, string name, BindingFlags flags, object[] args)
        {
            var sig = new StringBuilder(type.AssemblyQualifiedName).Append('|').Append(name).Append('|').Append((int)flags);
            foreach (object a in args) sig.Append('|').Append(a == null ? "null" : a.GetType().Name);
            string key = sig.ToString();
            if (_methods.TryGetValue(key, out MethodInfo cached)) return cached;
            MethodInfo found = null;
            for (Type t = type; t != null && found == null; t = t.BaseType)
            {
                foreach (MethodInfo m in t.GetMethods(flags | BindingFlags.DeclaredOnly))
                {
                    if (!Takes(m, name, args)) continue;
                    found = m;
                    break;
                }
            }
            _methods[key] = found;
            return found;
        }

        private static bool Takes(MethodInfo m, string name, object[] args)
        {
            if (m.Name != name || m.IsGenericMethodDefinition) return false;
            ParameterInfo[] ps = m.GetParameters();
            if (ps.Length != args.Length) return false;
            for (int i = 0; i < ps.Length; i++)
                if (!Fits(args[i], ps[i].ParameterType)) return false;
            return true;
        }

        private static bool Fits(object arg, Type to)
        {
            if (arg == null) return !to.IsValueType;
            if (to.IsInstanceOfType(arg)) return true;
            if (to.IsEnum) return arg is string || arg is int;
            if (arg is int || arg is double) return to.IsPrimitive;
            return false;
        }
    }
}
