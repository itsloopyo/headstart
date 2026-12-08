// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using UniversalHeadTracking.Unity.Profiles;
using Xunit;

namespace PathGame
{
    public class UhtPlayer
    {
        public static UhtPlayer Instance = new UhtPlayer();
        private float _health = 75f;
        public UhtInventory Inventory { get; } = new UhtInventory();
        public UhtPlayer Nobody;
        private int Twice(int x) => x * 2;
        public string Named(string s, bool loud) => loud ? s.ToUpperInvariant() : s;
        public string TypeName(Type t) => t.Name;
        public float Health => _health;
    }

    public class UhtInventory
    {
        public string Held = "torch";
    }

    public static class UhtRegistry<T>
    {
        public static string Which = typeof(T).Name;
    }
}

namespace UniversalHeadTracking.Unity.Tests
{
    // MemberPath's Unity hooks and its clock are statics both classes swap, so they run in turn.
    [Collection("MemberPath statics")]
    public class MemberPathTests
    {
        private sealed class Roots : IPathRoots
        {
            public readonly Dictionary<string, object> Values = new Dictionary<string, object>();
            public bool TryGetRoot(string name, out object value) => Values.TryGetValue(name, out value);
        }

        private static readonly TypeIndex Types = new TypeIndex();

        private static PathValue Eval(string path, Roots roots = null) => MemberPath.Parse(path).Evaluate(roots ?? new Roots(), Types);

        [Fact]
        public void A_static_root_reads_private_members_down_the_chain()
        {
            Assert.Equal(75f, Eval("PathGame.UhtPlayer.Instance._health").Value);
            Assert.Equal("torch", Eval("UhtPlayer.Instance.Inventory.Held").Value);
        }

        [Fact]
        public void Calls_take_literal_and_typeof_arguments()
        {
            Assert.Equal(14, Eval("UhtPlayer.Instance.Twice(7)").Value);
            Assert.Equal("HI", Eval("UhtPlayer.Instance.Named(\"hi\", true)").Value);
            Assert.Equal("UhtInventory", Eval("UhtPlayer.Instance.TypeName(typeof(PathGame.UhtInventory))").Value);
        }

        [Fact]
        public void A_generic_static_root_resolves_its_arguments()
        {
            Assert.Equal("UhtInventory", Eval("PathGame.UhtRegistry<PathGame.UhtInventory>.Which").Value);
        }

        [Fact]
        public void Find_all_reads_every_live_object_of_a_type_as_an_array()
        {
            Func<Type, object[]> was = MemberPath.UnityFindAll;
            try
            {
                MemberPath.UnityFindAll = t => new object[] { new PathGame.UhtPlayer(), new PathGame.UhtPlayer() };
                Assert.Equal(2, Eval("find_all(PathGame.UhtPlayer).Length").Value);
                Assert.Equal(PathStatus.Missing, Eval("find_all(PathGame.NoSuchType)").Status);
            }
            finally
            {
                MemberPath.UnityFindAll = was;
            }
        }

        [Fact]
        public void Find_all_keeps_its_search_until_asked_to_search_again_now()
        {
            Func<Type, object[]> was = MemberPath.UnityFindAll;
            Func<int> wasTick = MemberPath.Tick;
            try
            {
                // The kept search is asked for again half a second on: held still, however long the test takes.
                MemberPath.Tick = () => 0;
                int searches = 0;
                MemberPath.UnityFindAll = t =>
                {
                    searches++;
                    return new object[searches];
                };
                MemberPath path = MemberPath.Parse("find_all(PathGame.UhtPlayer)");
                Assert.True(path.FindsAll);
                Assert.False(MemberPath.Parse("find(PathGame.UhtPlayer)").FindsAll);
                Assert.Single((object[])path.Evaluate(new Roots(), Types).Value);
                Assert.Single((object[])path.Evaluate(new Roots(), Types).Value);
                path.SearchAgainNow();
                Assert.Equal(2, ((object[])path.Evaluate(new Roots(), Types).Value).Length);
                Assert.Equal(2, searches);
            }
            finally
            {
                MemberPath.UnityFindAll = was;
                MemberPath.Tick = wasTick;
            }
        }

        [Fact]
        public void Backend_roots_and_their_failures()
        {
            var roots = new Roots();
            roots.Values["camera"] = new PathGame.UhtPlayer();
            Assert.Equal(75f, Eval("$camera.Health", roots).Value);
            Assert.Equal(PathStatus.Missing, Eval("$nope.Health", roots).Status);
            roots.Values["camera"] = null;
            Assert.Equal(PathStatus.Null, Eval("$camera.Health", roots).Status);
        }

        [Fact]
        public void Null_on_the_way_and_missing_members_are_told_apart()
        {
            PathValue n = Eval("UhtPlayer.Instance.Nobody.Health");
            Assert.Equal(PathStatus.Null, n.Status);
            Assert.Contains("Nobody", n.Detail);
            PathValue m = Eval("UhtPlayer.Instance.Stamina");
            Assert.Equal(PathStatus.Missing, m.Status);
            Assert.Contains("Stamina", m.Detail);
            Assert.Equal(PathStatus.Missing, Eval("NoSuchUhtType.Instance").Status);
        }

        [Fact]
        public void A_destroyed_object_reads_as_null()
        {
            Func<object, bool> was = MemberPath.IsDestroyed;
            try
            {
                MemberPath.IsDestroyed = o => o is PathGame.UhtInventory;
                Assert.Equal(PathStatus.Null, Eval("UhtPlayer.Instance.Inventory.Held").Status);
            }
            finally
            {
                MemberPath.IsDestroyed = was;
            }
        }

        [Theory]
        [InlineData("")]
        [InlineData("UhtPlayer")]
        [InlineData("$camera.")]
        [InlineData("UhtPlayer.Instance.Twice(7")]
        [InlineData("UhtPlayer.Instance.Named(\"x)")]
        public void Rejects_malformed_paths(string text)
        {
            Assert.Throws<FormatException>(() => MemberPath.Parse(text));
        }
    }
}
