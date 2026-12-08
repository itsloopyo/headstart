// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using UniversalHeadTracking.Unity.Profiles;
using Xunit;

namespace PathCharacterization
{
    public enum CzMood { Calm, Angry }

    public class CzBase
    {
        protected static string Hidden = "base";
        private string _inherited = "inh";
        public static int Count() => 3;
        public string Inherited => _inherited;
    }

    public class CzThing : CzBase
    {
        public static CzThing Instance = new CzThing();
        public static CzThing None;
        public string Mood(CzMood m) => m.ToString();
        public float Half(float x) => x / 2;
        public string Pick(string s) => "string";
        public string Pick(int i) => "int";
        public string Loud(bool on) => on ? "on" : "off";
        public object Nothing() => null;
        public int WriteOnly { set { } }

        public class Inner
        {
            public static string Tag = "inner";
        }
    }

    public class CzFound
    {
        public string Name = "found";
    }

    public static class CzBox<T>
    {
        public static string Which = typeof(T).Name;
    }
}

namespace UniversalHeadTracking.Unity.Tests
{
    [Collection("MemberPath statics")]
    public class MemberPathCharacterizationTests
    {
        private sealed class Roots : IPathRoots
        {
            public readonly Dictionary<string, object> Values = new Dictionary<string, object>();
            public bool TryGetRoot(string name, out object value) => Values.TryGetValue(name, out value);
        }

        private static readonly TypeIndex Types = new TypeIndex();

        private static PathValue Eval(string path, Roots roots = null) => MemberPath.Parse(path).Evaluate(roots ?? new Roots(), Types);

        private static void Missing(string detail, string path)
        {
            PathValue v = Eval(path);
            Assert.Equal(PathStatus.Missing, v.Status);
            Assert.Equal(detail, v.Detail);
        }

        private static void Null(string detail, string path, Roots roots = null)
        {
            PathValue v = Eval(path, roots);
            Assert.Equal(PathStatus.Null, v.Status);
            Assert.Equal(detail, v.Detail);
        }

        [Theory]
        [InlineData("", "an empty path")]
        [InlineData("CzThing", "'CzThing' names no member after its type")]
        [InlineData("$", "'$': expected a name at 1")]
        [InlineData("$camera.", "'$camera.': expected a name at 8")]
        [InlineData("$a.b!", "'$a.b!': unexpected '!' at 4")]
        [InlineData("A.B.C(7", "'A.B.C(7': expected ',' or ')' at 7")]
        [InlineData("A.B(7 8)", "'A.B(7 8)': expected ',' or ')' at 6")]
        [InlineData("A.B(\"x)", "'A.B(\"x)': expected '\"' at 7")]
        [InlineData("A.B(x)", "'A.B(x)': expected an argument at 4")]
        [InlineData("A.B(99999999999)", "'A.B(99999999999)': '99999999999' is not a number at 4")]
        [InlineData("A.B(1.2.3)", "'A.B(1.2.3)': '1.2.3' is not a number at 4")]
        [InlineData("A.B(truely)", "'A.B(truely)': expected ',' or ')' at 8")]
        [InlineData("A.B(typeof(C)", "'A.B(typeof(C)': expected ',' or ')' at 13")]
        [InlineData("find(A.B", "'find(A.B': expected ')' at 8")]
        [InlineData("find_all(A.B.c", "'find_all(A.B.c': expected ')' at 14")]
        [InlineData("A<B.C", "'A<B.C': expected '>' at 5")]
        [InlineData("A.B C", "'A.B C': unexpected ' ' at 3")]
        public void What_parse_refuses_and_the_words_it_refuses_with(string text, string message)
        {
            FormatException e = Assert.Throws<FormatException>(() => MemberPath.Parse(text));
            Assert.Equal(message, e.Message);
        }

        [Fact]
        public void A_path_prints_as_it_was_written()
        {
            foreach (string text in new[] { "find(A.B).c(1 , \"x\")", "$camera.transform", "A.B<C>.d", "find_all(A).Length" })
                Assert.Equal(text, MemberPath.Parse(text).ToString());
        }

        [Fact]
        public void Members_are_found_on_base_types_and_nested_types_by_dotted_name()
        {
            Assert.Equal("inh", Eval("PathCharacterization.CzThing.Instance._inherited").Value);
            Assert.Equal("inh", Eval("CzThing.Instance.Inherited").Value);
            Assert.Equal("base", Eval("CzThing.Hidden").Value);
            Assert.Equal(3, Eval("CzThing.Count()").Value);
            Assert.Equal("inner", Eval("PathCharacterization.CzThing.Inner.Tag").Value);
            Assert.Equal("CzFound", Eval("PathCharacterization.CzBox<PathCharacterization.CzFound>.Which").Value);
            Assert.Equal("CzFound", Eval("CzBox< CzFound >.Which").Value);
        }

        [Fact]
        public void Arguments_are_fitted_to_the_method_they_pick()
        {
            Assert.Equal("Angry", Eval("CzThing.Instance.Mood(\"Angry\")").Value);
            Assert.Equal("Angry", Eval("CzThing.Instance.Mood(1)").Value);
            Assert.Equal(1.5f, Eval("CzThing.Instance.Half(3)").Value);
            Assert.Equal(1.25f, Eval("CzThing.Instance.Half(2.5)").Value);
            Assert.Equal(-1f, Eval("CzThing.Instance.Half( -2 )").Value);
            Assert.Equal("string", Eval("CzThing.Instance.Pick(\"x\")").Value);
            Assert.Equal("int", Eval("CzThing.Instance.Pick(4)").Value);
            Assert.Equal("off", Eval("CzThing.Instance.Loud(false)").Value);
            Assert.Equal(6, Eval("CzThing.Instance.Pick(\"a,b\").Length").Value);
        }

        [Fact]
        public void What_is_missing_is_named()
        {
            Missing("PathCharacterization.CzThing.Nope", "CzThing.Instance.Nope");
            Missing("PathCharacterization.CzThing.Nope", "CzThing.Nope");
            Missing("PathCharacterization.CzThing.WriteOnly", "CzThing.Instance.WriteOnly");
            Missing("PathCharacterization.CzThing.Mood with 2 argument(s)", "CzThing.Instance.Mood(1, 2)");
            Missing("PathCharacterization.CzThing.Loud with 1 argument(s)", "CzThing.Instance.Loud(\"x\")");
            Missing("no loaded type is named by 'NoSuchCz.Instance'", "NoSuchCz.Instance");
            Missing("no loaded type is named by 'PathCharacterization.CzBox<NoSuchCz>.Which'", "PathCharacterization.CzBox<NoSuchCz>.Which");
            Missing("type NoSuchCz is not loaded", "CzThing.Instance.Mood(typeof(NoSuchCz))");
            Missing("generic type NoSuchCz`1 is not loaded", "CzThing.Instance.Mood(typeof(NoSuchCz<CzFound>))");
            Missing("type NoSuchCz is not loaded", "CzThing.Instance.Mood(typeof(CzBox<NoSuchCz>))");
            Missing("$nope is not a root this backend has", "$nope.x");
        }

        [Fact]
        public void What_is_null_is_named()
        {
            Null("CzThing.Nothing is null", "CzThing.Instance.Nothing()");
            Null("CzThing.None is null", "CzThing.None.Mood(1)");
            var roots = new Roots();
            roots.Values["camera"] = null;
            Null("$camera is null", "$camera.x", roots);
        }

        [Fact]
        public void A_backend_root_alone_is_its_object()
        {
            var roots = new Roots();
            var thing = new PathCharacterization.CzFound();
            roots.Values["camera"] = thing;
            Assert.Same(thing, Eval("$camera", roots).Value);
            Assert.Equal("found", Eval("$camera.Name", roots).Value);
        }

        // Run at a negative tick count, which Environment.TickCount is from 24.9 to 49.7 days
        // after Windows started.
        [Fact]
        public void Find_keeps_what_it_found_and_waits_before_it_looks_again_after_a_miss()
        {
            Func<Type, object> was = MemberPath.UnityFind;
            Func<int> wasTick = MemberPath.Tick;
            try
            {
                MemberPath.Tick = () => -1000;
                int calls = 0;
                var live = new PathCharacterization.CzFound();
                MemberPath.UnityFind = t =>
                {
                    Assert.Equal(typeof(PathCharacterization.CzFound), t);
                    calls++;
                    return live;
                };
                MemberPath hit = MemberPath.Parse("find(PathCharacterization.CzFound).Name");
                Assert.Equal("found", hit.Evaluate(new Roots(), Types).Value);
                Assert.Equal("found", hit.Evaluate(new Roots(), Types).Value);
                Assert.Equal(1, calls);

                calls = 0;
                MemberPath.UnityFind = t =>
                {
                    calls++;
                    return null;
                };
                MemberPath miss = MemberPath.Parse("find(CzFound)");
                PathValue none = miss.Evaluate(new Roots(), Types);
                Assert.Equal(PathStatus.Null, none.Status);
                Assert.Equal("find(CzFound) is null", none.Detail);
                Assert.Equal(PathStatus.Null, miss.Evaluate(new Roots(), Types).Status);
                Assert.Equal(1, calls);

                calls = 0;
                PathValue noType = MemberPath.Parse("find(PathCharacterization.NoSuchCz).Name").Evaluate(new Roots(), Types);
                Assert.Equal(PathStatus.Missing, noType.Status);
                Assert.Equal("type PathCharacterization.NoSuchCz is not loaded", noType.Detail);
                Assert.Equal(0, calls);
            }
            finally
            {
                MemberPath.UnityFind = was;
                MemberPath.Tick = wasTick;
            }
        }

        [Fact]
        public void A_simple_name_two_types_share_is_no_type()
        {
            var types = new TypeIndex();
            Assert.Null(types.Find("Roots"));
            Assert.Equal(typeof(PathCharacterization.CzThing), types.Find("CzThing"));
            Assert.Equal(typeof(PathCharacterization.CzThing.Inner), types.Find("PathCharacterization.CzThing.Inner"));
            Assert.Null(types.Find("PathCharacterization.Inner"));
        }
    }
}
