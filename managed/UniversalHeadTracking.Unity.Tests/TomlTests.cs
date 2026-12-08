// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;
using UniversalHeadTracking.Unity.Profiles;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class TomlTests
    {
        [Fact]
        public void Reads_tables_arrays_of_tables_and_values()
        {
            TomlTable doc = Toml.Parse(@"
schema = 1 # trailing comment
[game]
name = ""Outer \""Wilds\""""
exe = 'OuterWilds.exe'
[[gate]]
kind = ""while_true""
path = ""$camera.enabled""
[[gate]]
kind = ""while_above""
value = -2.5
list = [
  1,
  ""two"", # a comment inside
  true,
]
inline = { a = 1, b = ""x"" }
");
            Assert.Equal(1L, doc["schema"]);
            var game = (TomlTable)doc["game"];
            Assert.Equal("Outer \"Wilds\"", game["name"]);
            Assert.Equal("OuterWilds.exe", game["exe"]);
            var gates = (List<object>)doc["gate"];
            Assert.Equal(2, gates.Count);
            var second = (TomlTable)gates[1];
            Assert.Equal(-2.5, second["value"]);
            var list = (List<object>)second["list"];
            Assert.Equal(new object[] { 1L, "two", true }, list.ToArray());
            Assert.Equal("x", ((TomlTable)second["inline"])["b"]);
        }

        [Fact]
        public void Reads_a_dotted_header_as_a_table_inside_a_table_before_or_after_its_parent()
        {
            TomlTable after = Toml.Parse("[first_person]\nbody = \"a\"\n[first_person.controls]\ncamera = \"cam\"\n[game]\nexe = \"x\"");
            var fp = (TomlTable)after["first_person"];
            Assert.Equal("a", fp["body"]);
            Assert.Equal("cam", ((TomlTable)fp["controls"])["camera"]);
            Assert.Equal("x", ((TomlTable)after["game"])["exe"]);

            TomlTable before = Toml.Parse("[first_person.controls]\ncamera = \"cam\"\n[first_person]\nbody = \"a\"");
            fp = (TomlTable)before["first_person"];
            Assert.Equal("a", fp["body"]);
            Assert.Equal("cam", ((TomlTable)fp["controls"])["camera"]);
            Assert.Throws<TomlException>(() => Toml.Parse("[t.u]\n[t]\n[t]"));
        }

        [Theory]
        [InlineData("a = 1\na = 2", 2)]
        [InlineData("a.b = 1", 1)]
        [InlineData("[t]\n[t]", 2)]
        [InlineData("a = \"open", 1)]
        [InlineData("x = 1\n\ny = ", 3)]
        [InlineData("[t.u]\n[t.u]", 2)]
        [InlineData("[t]\nu = 1\n[t.u]", 3)]
        [InlineData("[[t.u]]", 1)]
        [InlineData("[t]\nu = { x = 1 }\n[t.u.v]", 3)]
        [InlineData("[t]\nu = { x = 1 }\n[t.u]", 3)]
        public void Rejects_what_it_does_not_read_with_the_line(string text, int line)
        {
            TomlException e = Assert.Throws<TomlException>(() => Toml.Parse(text));
            Assert.StartsWith("line " + line + ":", e.Message);
        }
    }
}
