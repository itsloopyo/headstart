// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;
using UniversalHeadTracking.Unity.Profiles;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class TomlCharacterizationTests
    {
        [Theory]
        [InlineData("a = 1\na = 2", "line 2: 'a' is defined twice")]
        [InlineData("a.b = 1", "line 1: dotted keys are not supported: a.b")]
        [InlineData("[t]\n[t]", "line 2: [t] is defined twice")]
        [InlineData("a = \"open", "line 1: unterminated string")]
        [InlineData("a = \"open\nb = 1", "line 1: unterminated string")]
        [InlineData("a = 'open", "line 1: unterminated string")]
        [InlineData("x = 1\n\ny = ", "line 3: expected a value, found the end of the file")]
        [InlineData("y = \nz = 1", "line 1: expected a value, found the end of the line")]
        [InlineData("[[t.u]]", "line 1: dotted names are not supported for an array of tables: [[t.u]]")]
        [InlineData("t = 1\n[[t]]", "line 2: [[t]] but 't' is not an array of tables")]
        [InlineData("t = [1]\n[[t]]", "line 2: [[t]] but 't' is not an array of tables")]
        [InlineData("[t]\nu = { x = 1 }\n[t.u.v]", "line 3: [t.u.v] but 't.u' is not a table a header made")]
        [InlineData("[t]\nu = { x = 1 }\n[t.u]", "line 3: 'u' is defined twice")]
        [InlineData("[t]\nu = 1\n[t.u]", "line 3: 'u' is defined twice")]
        [InlineData("t = 1\n[t.u]", "line 2: [t.u] but 't' is not a table a header made")]
        [InlineData("[t.u]\n[t.u]", "line 2: [t.u] is defined twice")]
        [InlineData("[t.u]\n[t]\n[t]", "line 3: [t] is defined twice")]
        [InlineData("a = 1 2", "line 1: unexpected '2' after the value")]
        [InlineData("[t] x", "line 1: unexpected 'x' after the value")]
        [InlineData("a 1", "line 1: expected '=', found '1'")]
        [InlineData("= 1", "line 1: expected a key, found '='")]
        [InlineData("[t", "line 1: expected ']', found the end of the file")]
        [InlineData("[t\na = 1", "line 1: expected ']', found the end of the line")]
        [InlineData("[[t]", "line 1: expected ']', found the end of the file")]
        [InlineData("a = 1.2.3", "line 1: '1.2.3' is not a number")]
        [InlineData("a = 99999999999999999999", "line 1: '99999999999999999999' is not a number")]
        [InlineData("a = \"\\q\"", "line 1: unknown escape \\q")]
        [InlineData("a = \"\\u12", "line 1: short \\u escape")]
        [InlineData("a = \"\\uZZZZ\"", "line 1: bad \\u escape \\uZZZZ")]
        [InlineData("a = [1 2]", "line 1: expected ',' or ']' in an array, found '2'")]
        [InlineData("a = [1,\n", "line 2: expected a value, found the end of the file")]
        [InlineData("a = { b = 1", "line 1: expected '}', found the end of the file")]
        [InlineData("a = { b = 1,\n c = 2 }", "line 1: expected a key, found the end of the line")]
        [InlineData("a = { b = 1, b = 2 }", "line 1: 'b' is defined twice")]
        [InlineData("a = truex", "line 1: expected a value, found 't'")]
        [InlineData("a = 1\r\nb = 1\r\nb = 2\r\n", "line 3: 'b' is defined twice")]
        public void What_it_refuses_and_the_words_it_refuses_with(string text, string message)
        {
            TomlException e = Assert.Throws<TomlException>(() => Toml.Parse(text));
            Assert.Equal(message, e.Message);
        }

        [Fact]
        public void Strings_take_these_escapes_and_literal_strings_take_none()
        {
            TomlTable t = Toml.Parse("a = \"q\\\"\\\\\\n\\t\\r\\u0041\"\nb = 'c:\\dir\\n'\nc = \"\"\nd = ''");
            Assert.Equal("q\"\\\n\t\rA", t["a"]);
            Assert.Equal("c:\\dir\\n", t["b"]);
            Assert.Equal("", t["c"]);
            Assert.Equal("", t["d"]);
        }

        [Fact]
        public void Numbers_are_long_without_a_point_or_exponent_and_double_with_one()
        {
            TomlTable t = Toml.Parse("a = 1_000\nb = +7\nc = -3\nd = 1e3\ne = -0.5\nf = 2.5E-1\ng = 1_0.5");
            Assert.Equal(1000L, t["a"]);
            Assert.Equal(7L, t["b"]);
            Assert.Equal(-3L, t["c"]);
            Assert.Equal(1000.0, t["d"]);
            Assert.Equal(-0.5, t["e"]);
            Assert.Equal(0.25, t["f"]);
            Assert.Equal(10.5, t["g"]);
        }

        [Fact]
        public void Keys_are_bare_or_quoted_and_kept_in_file_order()
        {
            TomlTable t = Toml.Parse("b-c_1 = 1\n\"quoted key\" = 2\n'lit.key' = 3\n\ta\t=\ttrue # said\n# a comment\n\n[ s . \"u v\" ]\nx = false");
            Assert.Equal(new[] { "b-c_1", "quoted key", "lit.key", "a", "s" }, new List<string>(t.Keys).ToArray());
            Assert.Equal(1L, t["b-c_1"]);
            Assert.Equal(2L, t["quoted key"]);
            Assert.Equal(3L, t["lit.key"]);
            Assert.True((bool)t["a"]);
            Assert.True(t.Contains("a"));
            Assert.False(t.Contains("nope"));
            Assert.Null(t["nope"]);
            Assert.False((bool)((TomlTable)((TomlTable)t["s"])["u v"])["x"]);
        }

        [Fact]
        public void Arrays_run_over_lines_with_comments_and_a_trailing_comma()
        {
            TomlTable t = Toml.Parse("a = [\n  1, # one\n  2,\n\t# alone\n]\nb = [[1], [\"x\", true]]\nc = []\nd = [ { k = 1 }, {} ]");
            Assert.Equal(new object[] { 1L, 2L }, ((List<object>)t["a"]).ToArray());
            var b = (List<object>)t["b"];
            Assert.Equal(new object[] { 1L }, ((List<object>)b[0]).ToArray());
            Assert.Equal(new object[] { "x", true }, ((List<object>)b[1]).ToArray());
            Assert.Empty((List<object>)t["c"]);
            var d = (List<object>)t["d"];
            Assert.Equal(1L, ((TomlTable)d[0])["k"]);
            Assert.Empty(((TomlTable)d[1]).Keys);
        }

        [Fact]
        public void Inline_tables_take_quoted_keys_and_nest()
        {
            TomlTable t = Toml.Parse("a = { \"x y\" = 1, z = { w = 'v' }, l = [1] }");
            var a = (TomlTable)t["a"];
            Assert.Equal(new[] { "x y", "z", "l" }, new List<string>(a.Keys).ToArray());
            Assert.Equal(1L, a["x y"]);
            Assert.Equal("v", ((TomlTable)a["z"])["w"]);
        }

        [Fact]
        public void An_empty_array_takes_an_array_of_tables_header()
        {
            TomlTable t = Toml.Parse("t = []\n[[t]]\nx = 1\n[[t]]\nx = 2");
            var list = (List<object>)t["t"];
            Assert.Equal(2, list.Count);
            Assert.Equal(1L, ((TomlTable)list[0])["x"]);
            Assert.Equal(2L, ((TomlTable)list[1])["x"]);
        }

        [Fact]
        public void A_table_header_after_an_array_of_tables_goes_back_to_the_root()
        {
            TomlTable t = Toml.Parse("[[g]]\nx = 1\n[g2.inner]\ny = 2\n[[g]]\nx = 3\n[g2]\nz = 4");
            var g = (List<object>)t["g"];
            Assert.Equal(2, g.Count);
            Assert.Equal(3L, ((TomlTable)g[1])["x"]);
            var g2 = (TomlTable)t["g2"];
            Assert.Equal(new[] { "inner", "z" }, new List<string>(g2.Keys).ToArray());
            Assert.Equal(2L, ((TomlTable)g2["inner"])["y"]);
        }

        [Fact]
        public void An_empty_file_and_a_file_of_comments_are_an_empty_table()
        {
            Assert.Empty(Toml.Parse("").Keys);
            Assert.Empty(Toml.Parse("# only\r\n\r\n   # this\n").Keys);
        }
    }
}
