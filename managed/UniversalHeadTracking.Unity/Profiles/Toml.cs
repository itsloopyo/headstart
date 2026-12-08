// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;

namespace UniversalHeadTracking.Unity.Profiles
{
    /// <summary>A TOML table: keys in file order, values string, long, double, bool, List&lt;object&gt; or TomlTable.</summary>
    public sealed class TomlTable
    {
        private readonly Dictionary<string, object> _values = new Dictionary<string, object>();
        private readonly List<string> _order = new List<string>();

        public IList<string> Keys => _order;

        public bool Contains(string key) => _values.ContainsKey(key);

        public object this[string key] => _values.TryGetValue(key, out object v) ? v : null;

        internal void Set(string key, object value, int line)
        {
            if (_values.ContainsKey(key)) throw new TomlException(line, "'" + key + "' is defined twice");
            _values[key] = value;
            _order.Add(key);
        }
    }

    public sealed class TomlException : Exception
    {
        public TomlException(int line, string message) : base("line " + line + ": " + message) { }
    }

    /// <summary>
    /// The part of TOML profiles use: comments, [table] (dotted, [a.b], for a table inside a
    /// table), [[array of tables]], bare or quoted keys, basic and literal strings, integers, floats, booleans, arrays (over several lines),
    /// and inline tables. Anything else is an error naming its line; nothing is guessed.
    /// </summary>
    public static class Toml
    {
        public static TomlTable Parse(string text)
        {
            var root = new TomlTable();
            var p = new Parser(text);
            TomlTable current = root;
            var definedTables = new HashSet<string>();
            // Tables made only as the parent of a dotted header, which a header of their own may still define.
            var implicitTables = new HashSet<string>();
            while (true)
            {
                p.SkipBlankLinesAndComments();
                if (p.AtEnd) break;
                int line = p.Line;
                if (p.Peek() == '[')
                {
                    bool array = p.ReadHeader(out List<string> path);
                    current = array ? AddToArrayOfTables(root, path, line) : OpenTable(root, path, line, definedTables, implicitTables);
                    continue;
                }
                string key = p.ReadKey();
                p.SkipSpaces();
                p.Expect('=');
                p.SkipSpaces();
                object value = p.ReadValue();
                current.Set(key, value, line);
                p.EndOfLine();
            }
            return root;
        }

        private static TomlTable AddToArrayOfTables(TomlTable root, List<string> path, int line)
        {
            string name = string.Join(".", path.ToArray());
            if (path.Count > 1) throw new TomlException(line, "dotted names are not supported for an array of tables: [[" + name + "]]");
            object existing = root[name];
            List<object> list;
            if (existing == null)
            {
                list = new List<object>();
                root.Set(name, list, line);
            }
            else
            {
                list = existing as List<object>;
                if (list == null || (list.Count > 0 && !(list[0] is TomlTable)))
                    throw new TomlException(line, "[[" + name + "]] but '" + name + "' is not an array of tables");
            }
            var table = new TomlTable();
            list.Add(table);
            return table;
        }

        private static TomlTable OpenTable(TomlTable root, List<string> path, int line, HashSet<string> definedTables, HashSet<string> implicitTables)
        {
            string name = string.Join(".", path.ToArray());
            if (!definedTables.Add(name)) throw new TomlException(line, "[" + name + "] is defined twice");
            TomlTable parent = root;
            for (int i = 0; i < path.Count - 1; i++)
            {
                string at = string.Join(".", path.GetRange(0, i + 1).ToArray());
                object o = parent[path[i]];
                if (o == null)
                {
                    var made = new TomlTable();
                    parent.Set(path[i], made, line);
                    implicitTables.Add(at);
                    parent = made;
                }
                // An inline table is complete as written; only a header's table takes more.
                else if (o is TomlTable t && (definedTables.Contains(at) || implicitTables.Contains(at))) parent = t;
                else throw new TomlException(line, "[" + name + "] but '" + at + "' is not a table a header made");
            }
            string last = path[path.Count - 1];
            if (implicitTables.Remove(name)) return (TomlTable)parent[last];
            var table = new TomlTable();
            parent.Set(last, table, line);
            return table;
        }

        private sealed class Parser
        {
            private const int UnicodeEscapeDigits = 4;

            private readonly string _s;
            private int _i;

            public Parser(string s)
            {
                _s = s.Replace("\r\n", "\n");
                Line = 1;
            }

            public int Line { get; private set; }
            public bool AtEnd => _i >= _s.Length;

            public char Peek(int ahead = 0) => _i + ahead < _s.Length ? _s[_i + ahead] : '\0';

            public void Advance(int n = 1)
            {
                for (int k = 0; k < n && _i < _s.Length; k++)
                {
                    if (_s[_i] == '\n') Line++;
                    _i++;
                }
            }

            public void SkipSpaces()
            {
                while (!AtEnd && (Peek() == ' ' || Peek() == '\t')) Advance();
            }

            private void SkipComment()
            {
                if (Peek() == '#')
                    while (!AtEnd && Peek() != '\n') Advance();
            }

            public void SkipBlankLinesAndComments()
            {
                while (!AtEnd)
                {
                    SkipSpaces();
                    SkipComment();
                    if (Peek() == '\n') Advance();
                    else break;
                }
            }

            // Inside an array, newlines and comments are whitespace.
            private void SkipArrayWhitespace()
            {
                while (!AtEnd)
                {
                    char c = Peek();
                    if (c == ' ' || c == '\t' || c == '\n') Advance();
                    else if (c == '#') SkipComment();
                    else break;
                }
            }

            public void EndOfLine()
            {
                SkipSpaces();
                SkipComment();
                if (AtEnd) return;
                if (Peek() != '\n') throw new TomlException(Line, "unexpected '" + Peek() + "' after the value");
                Advance();
            }

            public void Expect(char c)
            {
                if (Peek() != c) throw new TomlException(Line, "expected '" + c + "', found " + Describe(Peek()));
                Advance();
            }

            private static string Describe(char c) => c == '\0' ? "the end of the file" : c == '\n' ? "the end of the line" : "'" + c + "'";

            // A [table] or [[array of tables]] line, whole. True for an array of tables.
            public bool ReadHeader(out List<string> path)
            {
                bool array = Peek(1) == '[';
                Advance(array ? 2 : 1);
                SkipSpaces();
                path = ReadKeyParts();
                SkipSpaces();
                Expect(']');
                if (array) Expect(']');
                EndOfLine();
                return array;
            }

            public string ReadKey()
            {
                List<string> parts = ReadKeyParts();
                if (parts.Count > 1) throw new TomlException(Line, "dotted keys are not supported: " + string.Join(".", parts.ToArray()));
                return parts[0];
            }

            public List<string> ReadKeyParts()
            {
                var parts = new List<string>();
                while (true)
                {
                    SkipSpaces();
                    string part;
                    if (Peek() == '"') part = ReadBasicString();
                    else if (Peek() == '\'') part = ReadLiteralString();
                    else
                    {
                        int start = _i;
                        while (!AtEnd && (char.IsLetterOrDigit(Peek()) || Peek() == '_' || Peek() == '-')) Advance();
                        if (_i == start) throw new TomlException(Line, "expected a key, found " + Describe(Peek()));
                        part = _s.Substring(start, _i - start);
                    }
                    parts.Add(part);
                    SkipSpaces();
                    if (Peek() != '.') break;
                    Advance();
                }
                return parts;
            }

            public object ReadValue()
            {
                char c = Peek();
                if (c == '"') return ReadBasicString();
                if (c == '\'') return ReadLiteralString();
                if (c == '[') return ReadArray();
                if (c == '{') return ReadInlineTable();
                if (Match("true")) return true;
                if (Match("false")) return false;
                return ReadNumber();
            }

            private bool Match(string word)
            {
                if (string.CompareOrdinal(_s, _i, word, 0, word.Length) != 0) return false;
                char after = Peek(word.Length);
                if (char.IsLetterOrDigit(after) || after == '_') return false;
                Advance(word.Length);
                return true;
            }

            private object ReadNumber()
            {
                int start = _i;
                while (!AtEnd && "+-0123456789._eE".IndexOf(Peek()) >= 0) Advance();
                string raw = _s.Substring(start, _i - start).Replace("_", "");
                if (raw.Length == 0) throw new TomlException(Line, "expected a value, found " + Describe(Peek()));
                if (raw.IndexOfAny(new[] { '.', 'e', 'E' }) < 0)
                {
                    if (long.TryParse(raw, NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture, out long l)) return l;
                }
                else if (double.TryParse(raw, NumberStyles.Float, CultureInfo.InvariantCulture, out double d))
                {
                    return d;
                }
                throw new TomlException(Line, "'" + raw + "' is not a number");
            }

            private List<object> ReadArray()
            {
                Expect('[');
                var list = new List<object>();
                while (true)
                {
                    SkipArrayWhitespace();
                    if (Peek() == ']')
                    {
                        Advance();
                        return list;
                    }
                    list.Add(ReadValue());
                    SkipArrayWhitespace();
                    if (Peek() == ',')
                    {
                        Advance();
                        continue;
                    }
                    if (Peek() != ']') throw new TomlException(Line, "expected ',' or ']' in an array, found " + Describe(Peek()));
                }
            }

            private TomlTable ReadInlineTable()
            {
                Expect('{');
                var t = new TomlTable();
                SkipSpaces();
                if (Peek() == '}')
                {
                    Advance();
                    return t;
                }
                while (true)
                {
                    SkipSpaces();
                    int line = Line;
                    string key = ReadKey();
                    SkipSpaces();
                    Expect('=');
                    SkipSpaces();
                    t.Set(key, ReadValue(), line);
                    SkipSpaces();
                    if (Peek() == ',')
                    {
                        Advance();
                        continue;
                    }
                    Expect('}');
                    return t;
                }
            }

            private string ReadLiteralString()
            {
                Expect('\'');
                int start = _i;
                while (!AtEnd && Peek() != '\'' && Peek() != '\n') Advance();
                if (Peek() != '\'') throw new TomlException(Line, "unterminated string");
                string s = _s.Substring(start, _i - start);
                Advance();
                return s;
            }

            private string ReadBasicString()
            {
                Expect('"');
                var sb = new StringBuilder();
                while (true)
                {
                    if (AtEnd || Peek() == '\n') throw new TomlException(Line, "unterminated string");
                    char c = Peek();
                    Advance();
                    if (c == '"') return sb.ToString();
                    if (c != '\\')
                    {
                        sb.Append(c);
                        continue;
                    }
                    sb.Append(ReadEscape());
                }
            }

            private char ReadEscape()
            {
                char e = Peek();
                Advance();
                switch (e)
                {
                    case '"': return '"';
                    case '\\': return '\\';
                    case 'n': return '\n';
                    case 't': return '\t';
                    case 'r': return '\r';
                    case 'u':
                        if (_i + UnicodeEscapeDigits > _s.Length) throw new TomlException(Line, "short \\u escape");
                        string digits = _s.Substring(_i, UnicodeEscapeDigits);
                        if (!int.TryParse(digits, NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out int code))
                            throw new TomlException(Line, "bad \\u escape \\u" + digits);
                        Advance(UnicodeEscapeDigits);
                        return (char)code;
                    default: throw new TomlException(Line, "unknown escape \\" + e);
                }
            }
        }
    }
}
