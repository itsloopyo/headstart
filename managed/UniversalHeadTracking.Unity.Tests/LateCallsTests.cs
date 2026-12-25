// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class LateCallsTests
    {
        private static readonly MethodInfo Update = typeof(string).GetMethod("Trim", Type.EmptyTypes);
        private static readonly MethodInfo Other = typeof(string).GetMethod("ToUpper", Type.EmptyTypes);

        private readonly LateCalls _calls = new LateCalls();
        private readonly List<object> _ran = new List<object>();

        private void Run() => _calls.Run(c => _ran.Add(c.Value));

        // Subnautica's waves went on by a step between the left eye's picture and the right one's (review of 2026-12-25).
        [Fact]
        public void What_both_eyes_cameras_call_runs_once_after_them()
        {
            object sea = new object();
            Assert.True(_calls.Keep(Update, sea, true));
            Assert.Empty(_ran);
            Assert.True(_calls.Keep(Update, sea, true));
            Run();
            Assert.Equal(new[] { sea }, _ran);
        }

        [Fact]
        public void It_is_the_games_own_call_where_no_eye_is_drawn()
        {
            Assert.False(_calls.Keep(Update, new object(), false));
            Run();
            Assert.Empty(_ran);
        }

        [Fact]
        public void Each_object_and_each_method_has_its_own()
        {
            object sea = new object(), lake = new object();
            _calls.Keep(Update, sea, true);
            _calls.Keep(Update, lake, true);
            _calls.Keep(Other, sea, true);
            Run();
            Assert.Equal(new[] { sea, lake, sea }, _ran);
        }

        [Fact]
        public void The_call_goes_through_as_it_is_run_and_the_next_frame_starts_with_none()
        {
            object sea = new object();
            _calls.Keep(Update, sea, true);
            _calls.Run(c => Assert.False(_calls.Keep(c.Key, c.Value, true)));
            Run();
            Assert.Empty(_ran);
        }

        [Fact]
        public void One_that_throws_is_not_run_again()
        {
            _calls.Keep(Update, new object(), true);
            Assert.Throws<InvalidOperationException>(() => _calls.Run(c => throw new InvalidOperationException()));
            Run();
            Assert.Empty(_ran);
            Assert.True(_calls.Keep(Update, new object(), true));
        }
    }
}
