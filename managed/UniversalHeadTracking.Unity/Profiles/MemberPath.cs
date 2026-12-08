// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Globalization;
using System.Reflection;
using System.Text;

namespace UniversalHeadTracking.Unity.Profiles
{
    public enum PathStatus
    {
        /// <summary>The path read a value (which may be a boxed false or 0).</summary>
        Ok,
        /// <summary>Every name resolved but a link on the way, or the value, was null.</summary>
        Null,
        /// <summary>A type or member the path names does not exist (yet): assemblies may still be loading.</summary>
        Missing,
    }

    public struct PathValue
    {
        public PathStatus Status;
        public object Value;
        /// <summary>What was missing or null, for the log.</summary>
        public string Detail;

        public bool Ok => Status == PathStatus.Ok;

        public static PathValue Of(object v) => new PathValue { Status = PathStatus.Ok, Value = v };
        public static PathValue MissingAt(string what) => new PathValue { Status = PathStatus.Missing, Detail = what };
    }

    /// <summary>The roots a path can start from besides a type: the backend's own objects, by name.</summary>
    public interface IPathRoots
    {
        /// <summary>The object for "$name", or false when the backend has no such root.</summary>
        bool TryGetRoot(string name, out object value);
    }

    /// <summary>
    /// A reflected path into the game, the Unity counterpart of the Unreal backend's
    /// ue::Path. Grammar:
    /// <code>
    ///   path   := root ('.' member)*
    ///   root   := '$' name                 the backend's own objects ($camera, $player)
    ///           | 'find(' type ')'         the first live object of a Unity type
    ///           | 'find_all(' type ')'     every live object of a Unity type, as an array
    ///           | type                     static members of a game type
    ///   type   := dotted.name ('&lt;' type (',' type)* '&gt;')?
    ///   member := name ('(' (arg (',' arg)*)? ')')?
    ///   arg    := number | "string" | true | false | 'typeof(' type ')'
    /// </code>
    /// A dotted type is taken as the longest prefix of the names that is a loaded type,
    /// by full name or, failing that, by a simple name that only one loaded type has.
    /// Members are fields, properties or methods, public or not. A destroyed Unity object
    /// reads as null, as Unity's own == does.
    /// </summary>
    public sealed class MemberPath
    {
        private readonly string _text;
        private readonly RootKind _rootKind;
        private readonly string _rootName;          // $name
        private readonly TypeRef _rootType;         // find(T) or a static root
        private readonly List<string> _rootNames;   // the dotted names a static root is cut from
        private readonly List<Member> _members;     // all members after the root, before the type cut for static roots

        private Type _resolvedType;
        private int _firstMember;                   // index into _members after the static type cut

        private enum RootKind { Backend, Find, FindAll, Static }

        private sealed class TypeRef
        {
            public List<string> Names = new List<string>();
            public List<TypeRef> Arguments = new List<TypeRef>();
            // Joined at the first lookup, after the parse has given every name.
            private string _dotted;
            private string _definition;

            public string Dotted => _dotted ?? (_dotted = string.Join(".", Names.ToArray()));
            public string Definition => _definition ?? (_definition = Dotted + "`" + Arguments.Count);
            public override string ToString() =>
                Dotted +
                (Arguments.Count == 0 ? "" : "<" + string.Join(",", Arguments.ConvertAll(a => a.ToString()).ToArray()) + ">");
        }

        private sealed class Member
        {
            public string Name;
            public bool IsCall;
            public List<object> Arguments = new List<object>();   // literal values; TypeRef for typeof
            public TypeRef Generic;                               // a type's generic arguments, only on a static root's last name

            // From the last read, so a path read every frame looks nothing up and builds no string again.
            public object[] CallArguments;
            public Type MethodOn;
            public BindingFlags MethodFlags;
            public MethodInfo Method;
            public ParameterInfo[] Parameters;
            private Type _nullOn;
            private string _nullDetail;
            private Type _missingOn;
            private string _missingDetail;

            public string NullDetail(Type type)
            {
                if (type != _nullOn)
                {
                    _nullDetail = type.Name + "." + Name + " is null";
                    _nullOn = type;
                }
                return _nullDetail;
            }

            public string MissingDetail(Type type)
            {
                if (type != _missingOn)
                {
                    _missingDetail = type.FullName + "." + Name + (IsCall ? " with " + Arguments.Count + " argument(s)" : "");
                    _missingOn = type;
                }
                return _missingDetail;
            }
        }

        // How long a find() or find_all() root waits before it searches the live objects again.
        private const int SearchAgainMs = 500;

        private object _found;
        private object[] _foundAll;
        private int _nextSearchTick;
        private bool _searched;
        private string _rootNull;

        public override string ToString() => _text;

        private MemberPath(string text, RootKind kind, string rootName, TypeRef rootType, List<string> rootNames, List<Member> members)
        {
            _text = text;
            _rootKind = kind;
            _rootName = rootName;
            _rootType = rootType;
            _rootNames = rootNames;
            _members = members;
        }

        public static MemberPath Parse(string text)
        {
            if (string.IsNullOrEmpty(text)) throw new FormatException("an empty path");
            var p = new Reader(text);
            MemberPath path;
            if (p.Peek == '$')
            {
                p.Next();
                string name = p.Name();
                path = new MemberPath(text, RootKind.Backend, name, null, null, p.Members());
            }
            else if (p.Take("find("))
            {
                TypeRef type = p.Type();
                p.Expect(')');
                path = new MemberPath(text, RootKind.Find, null, type, null, p.Members());
            }
            else if (p.Take("find_all("))
            {
                TypeRef type = p.Type();
                p.Expect(')');
                path = new MemberPath(text, RootKind.FindAll, null, type, null, p.Members());
            }
            else
            {
                // A static root: the names before the first call or generic are type and
                // member names together; which is which is decided once types are loaded.
                List<Member> all = p.Members(first: true);
                var names = new List<string>();
                foreach (Member m in all)
                {
                    names.Add(m.Name);
                    if (m.IsCall || m.Generic != null) break;
                }
                path = new MemberPath(text, RootKind.Static, null, null, names, all);
            }
            if (!p.AtEnd) throw new FormatException("'" + text + "': unexpected '" + p.Peek + "' at " + p.Position);
            if (path._rootKind == RootKind.Static && path._members.Count < 2)
                throw new FormatException("'" + text + "' names no member after its type");
            return path;
        }

        public PathValue Evaluate(IPathRoots roots, TypeIndex types)
        {
            PathValue root = Root(roots, types, out int next);
            if (!root.Ok) return root;
            object current = root.Value;
            for (int i = next; i < _members.Count; i++)
            {
                PathValue v = ReadInstance(current, _members[i], types);
                if (!v.Ok) return v;
                current = v.Value;
            }
            return PathValue.Of(current);
        }

        // What the path starts from, and the index in _members of the first member read from it.
        private PathValue Root(IPathRoots roots, TypeIndex types, out int next)
        {
            next = 0;
            switch (_rootKind)
            {
                case RootKind.Backend:
                    if (!roots.TryGetRoot(_rootName, out object root))
                        return PathValue.MissingAt("$" + _rootName + " is not a root this backend has");
                    if (IsNull(root)) return NullWith(_rootNull ?? (_rootNull = "$" + _rootName + " is null"));
                    return PathValue.Of(root);
                case RootKind.Find:
                    return Found(types);
                case RootKind.FindAll:
                    return FoundAll(types);
                default:
                    if (_resolvedType == null && !CutStaticRoot(types, out string missing)) return PathValue.MissingAt(missing);
                    next = _firstMember + 1;
                    return ReadStatic(_resolvedType, _members[_firstMember], types);
            }
        }

        private PathValue Found(TypeIndex types)
        {
            Type t = Resolve(_rootType, types, out string missing);
            if (t == null) return PathValue.MissingAt(missing);
            // FindObjectOfType walks every live object: the one found is kept until it
            // is destroyed, and a miss is not looked for again for half a second.
            if (IsNull(_found) && SearchDue())
            {
                _found = UnityFind(t);
                SearchAgainLater();
            }
            if (IsNull(_found)) return NullWith(_rootNull ?? (_rootNull = "find(" + _rootType + ") is null"));
            return PathValue.Of(_found);
        }

        private PathValue FoundAll(TypeIndex types)
        {
            Type t = Resolve(_rootType, types, out string missing);
            if (t == null) return PathValue.MissingAt(missing);
            if (_foundAll == null || SearchDue())
            {
                _foundAll = UnityFindAll(t);
                SearchAgainLater();
            }
            return PathValue.Of(_foundAll);
        }

        private bool SearchDue() => !_searched || unchecked(Tick() - _nextSearchTick) >= 0;

        /// <summary>Whether the path starts at find_all(), whose objects are searched for again only every half second.</summary>
        public bool FindsAll => _rootKind == RootKind.FindAll;

        /// <summary>The next read of a find() or find_all() root searches the live objects, however recent the last search.</summary>
        public void SearchAgainNow() => _searched = false;

        private void SearchAgainLater()
        {
            _searched = true;
            _nextSearchTick = unchecked(Tick() + SearchAgainMs);
        }

        // The longest prefix of the leading names that is a type; the rest are members.
        private bool CutStaticRoot(TypeIndex types, out string missing)
        {
            for (int n = System.Math.Min(_rootNames.Count, _members.Count - 1); n >= 1; n--)
            {
                var typeRef = new TypeRef();
                typeRef.Names.AddRange(_rootNames.GetRange(0, n));
                if (_members[n - 1].Generic != null) typeRef.Arguments = _members[n - 1].Generic.Arguments;
                Type t = Resolve(typeRef, types, out missing);
                if (t == null) continue;
                _resolvedType = t;
                _firstMember = n;
                return true;
            }
            missing = "no loaded type is named by '" + _text + "'";
            return false;
        }

        private static Type Resolve(TypeRef r, TypeIndex types, out string missing)
        {
            if (r.Arguments.Count == 0)
            {
                Type t = types.Find(r.Dotted);
                missing = t == null ? "type " + r.Dotted + " is not loaded" : null;
                return t;
            }
            Type definition = types.Find(r.Definition);
            if (definition == null)
            {
                missing = "generic type " + r.Definition + " is not loaded";
                return null;
            }
            var args = new Type[r.Arguments.Count];
            for (int i = 0; i < args.Length; i++)
            {
                args[i] = Resolve(r.Arguments[i], types, out missing);
                if (args[i] == null) return null;
            }
            missing = null;
            return definition.MakeGenericType(args);
        }

        private const BindingFlags Any = BindingFlags.Public | BindingFlags.NonPublic;

        private static PathValue ReadStatic(Type type, Member m, TypeIndex types) =>
            Read(type, null, m, Any | BindingFlags.Static | BindingFlags.FlattenHierarchy, types);

        private static PathValue ReadInstance(object target, Member m, TypeIndex types) =>
            Read(target.GetType(), target, m, Any | BindingFlags.Instance, types);

        private static PathValue Read(Type type, object target, Member m, BindingFlags flags, TypeIndex types)
        {
            object value;
            string missing;
            bool there = m.IsCall
                ? TryCall(type, target, m, flags, types, out value, out missing)
                : TryGet(type, target, m, flags, types, out value, out missing);
            if (!there) return PathValue.MissingAt(missing);
            if (IsNull(value)) return NullWith(m.NullDetail(type));
            return PathValue.Of(value);
        }

        // `detail` is kept by the path, so a read that finds null every frame builds no string.
        private static PathValue NullWith(string detail) => new PathValue { Status = PathStatus.Null, Detail = detail };

        private static bool TryCall(Type type, object target, Member m, BindingFlags flags, TypeIndex types, out object value, out string missing)
        {
            value = null;
            missing = null;
            object[] args = m.CallArguments ?? (m.CallArguments = new object[m.Arguments.Count]);
            for (int i = 0; i < args.Length; i++)
            {
                if (!(m.Arguments[i] is TypeRef typeOf))
                {
                    args[i] = m.Arguments[i];
                    continue;
                }
                args[i] = Resolve(typeOf, types, out missing);
                if (args[i] == null) return false;
            }
            // The arguments' types are the same at every read of this member, so the method found
            // for a type stays the one TypeIndex.Method would find for it.
            if (type != m.MethodOn || flags != m.MethodFlags)
            {
                m.Method = types.Method(type, m.Name, flags, args);
                m.Parameters = m.Method?.GetParameters();
                m.MethodOn = type;
                m.MethodFlags = flags;
            }
            MethodInfo method = m.Method;
            if (method == null)
            {
                missing = m.MissingDetail(type);
                return false;
            }
            ParameterInfo[] ps = m.Parameters;
            for (int i = 0; i < args.Length; i++) args[i] = Coerce(args[i], ps[i].ParameterType);
            value = method.Invoke(target, args);
            return true;
        }

        private static bool TryGet(Type type, object target, Member m, BindingFlags flags, TypeIndex types, out object value, out string missing)
        {
            value = null;
            missing = null;
            MemberInfo member = types.FieldOrProperty(type, m.Name, flags);
            if (member == null)
            {
                missing = m.MissingDetail(type);
                return false;
            }
            value = member is FieldInfo f ? f.GetValue(target) : ((PropertyInfo)member).GetValue(target, null);
            return true;
        }

        private static object Coerce(object arg, Type to)
        {
            if (arg == null || to.IsInstanceOfType(arg)) return arg;
            if (to.IsEnum)
            {
                if (arg is string s) return Enum.Parse(to, s);
                return Enum.ToObject(to, Convert.ToInt64(arg, CultureInfo.InvariantCulture));
            }
            return Convert.ChangeType(arg, to, CultureInfo.InvariantCulture);
        }

        public static Func<int> Tick = () => Environment.TickCount;
        /// <summary>Set by the Unity runtime: Object.FindObjectOfType(Type).</summary>
        public static Func<Type, object> UnityFind = t => throw new InvalidOperationException("find() needs the Unity runtime");
        public static Func<Type, object[]> UnityFindAll = t => throw new InvalidOperationException("find_all() needs the Unity runtime");

        /// <summary>Set by the Unity runtime: whether an object is a destroyed UnityEngine.Object.</summary>
        public static Func<object, bool> IsDestroyed = o => false;

        public static bool IsNull(object o) => o == null || IsDestroyed(o);

        private sealed class Reader
        {
            private readonly string _s;
            private int _i;

            public Reader(string s) { _s = s; }

            public bool AtEnd => _i >= _s.Length;
            public char Peek => _i < _s.Length ? _s[_i] : '\0';
            public int Position => _i;

            public void Next() { _i++; }

            public bool Take(string word)
            {
                if (string.CompareOrdinal(_s, _i, word, 0, word.Length) != 0) return false;
                _i += word.Length;
                return true;
            }

            public void Expect(char c)
            {
                if (Peek != c) throw new FormatException("'" + _s + "': expected '" + c + "' at " + _i);
                _i++;
            }

            private void Spaces()
            {
                while (!AtEnd && Peek == ' ') _i++;
            }

            public string Name()
            {
                int start = _i;
                while (!AtEnd && (char.IsLetterOrDigit(Peek) || Peek == '_' || Peek == '`' || Peek == '+')) _i++;
                if (_i == start) throw new FormatException("'" + _s + "': expected a name at " + _i);
                return _s.Substring(start, _i - start);
            }

            public TypeRef Type()
            {
                var t = new TypeRef();
                t.Names.Add(Name());
                while (Peek == '.')
                {
                    _i++;
                    t.Names.Add(Name());
                }
                if (Peek == '<') t.Arguments = TypeArguments();
                return t;
            }

            private List<TypeRef> TypeArguments()
            {
                Expect('<');
                var list = new List<TypeRef>();
                while (true)
                {
                    Spaces();
                    list.Add(Type());
                    Spaces();
                    if (Peek == ',')
                    {
                        _i++;
                        continue;
                    }
                    Expect('>');
                    return list;
                }
            }

            // Members separated by dots. `first`: the path opens with them (a static root).
            public List<Member> Members(bool first = false)
            {
                var list = new List<Member>();
                bool needDot = !first;
                while (!AtEnd)
                {
                    if (needDot)
                    {
                        if (Peek != '.') break;
                        _i++;
                    }
                    needDot = true;
                    var m = new Member { Name = Name() };
                    if (Peek == '<')
                    {
                        m.Generic = new TypeRef { Arguments = TypeArguments() };
                    }
                    if (Peek == '(')
                    {
                        m.IsCall = true;
                        CallArguments(m.Arguments);
                    }
                    list.Add(m);
                }
                return list;
            }

            private void CallArguments(List<object> arguments)
            {
                Expect('(');
                Spaces();
                while (Peek != ')')
                {
                    arguments.Add(Argument());
                    Spaces();
                    if (Peek == ',')
                    {
                        _i++;
                        Spaces();
                    }
                    else if (Peek != ')') throw new FormatException("'" + _s + "': expected ',' or ')' at " + _i);
                }
                _i++;
            }

            private object Argument()
            {
                if (Peek == '"')
                {
                    _i++;
                    var sb = new StringBuilder();
                    while (!AtEnd && Peek != '"') sb.Append(_s[_i++]);
                    Expect('"');
                    return sb.ToString();
                }
                if (Take("typeof("))
                {
                    TypeRef t = Type();
                    Expect(')');
                    return t;
                }
                if (Take("true")) return true;
                if (Take("false")) return false;
                int start = _i;
                while (!AtEnd && "+-0123456789.".IndexOf(Peek) >= 0) _i++;
                string raw = _s.Substring(start, _i - start);
                if (raw.Length == 0) throw new FormatException("'" + _s + "': expected an argument at " + _i);
                if (raw.IndexOf('.') >= 0)
                {
                    if (double.TryParse(raw, NumberStyles.Float, CultureInfo.InvariantCulture, out double d)) return d;
                }
                else if (int.TryParse(raw, NumberStyles.Integer, CultureInfo.InvariantCulture, out int n))
                {
                    return n;
                }
                throw new FormatException("'" + _s + "': '" + raw + "' is not a number at " + start);
            }
        }
    }
}
