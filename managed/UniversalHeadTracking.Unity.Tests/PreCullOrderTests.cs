// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class PreCullOrderTests
    {
        // Camera.CameraCallback's shape; the host's UnityEngine is not built here.
        private delegate void CameraCallback(object camera);

        [Fact]
        public void The_backends_callback_runs_before_the_games_own_that_were_added_earlier()
        {
            var ran = new List<string>();
            CameraCallback before = c => ran.Add("game 1");
            before += c => ran.Add("game 2");
            CameraCallback after = before;
            after += c => ran.Add("backend");

            var order = (CameraCallback)CallbackOrder.PutAddedFirst(before, after, out Delegate[] others);
            order(null);

            Assert.Equal(new[] { "backend", "game 1", "game 2" }, ran);
            Assert.Equal(2, others.Length);
        }

        [Fact]
        public void With_nothing_else_on_the_list_the_backends_callback_is_all_there_is()
        {
            var ran = new List<string>();
            CameraCallback after = c => ran.Add("backend");

            var order = (CameraCallback)CallbackOrder.PutAddedFirst(null, after, out Delegate[] others);
            order(null);

            Assert.Equal(new[] { "backend" }, ran);
            Assert.Empty(others);
        }

        [Fact]
        public void The_backends_callback_comes_off_again_after_it_was_moved()
        {
            var ran = new List<string>();
            CameraCallback game = c => ran.Add("game");
            CameraCallback backend = c => ran.Add("backend");

            var order = (CameraCallback)CallbackOrder.PutAddedFirst(game, game + backend, out Delegate[] _);
            order -= backend;
            order(null);

            Assert.Equal(new[] { "game" }, ran);
        }

        [Fact]
        public void A_list_changed_other_than_by_one_added_callback_is_refused()
        {
            CameraCallback a = c => { };
            CameraCallback b = c => { };
            CameraCallback backend = c => { };

            Assert.Throws<InvalidOperationException>(() => CallbackOrder.PutAddedFirst(a, backend, out Delegate[] _));
            Assert.Throws<InvalidOperationException>(() => CallbackOrder.PutAddedFirst(a + b, b + a + backend, out Delegate[] _));
            Assert.Throws<InvalidOperationException>(() => CallbackOrder.PutAddedFirst(a, a, out Delegate[] _));
        }

        [Fact]
        public void A_callback_wrapping_another_delegate_is_named_by_the_one_it_wraps()
        {
            Action<object> inner = Named;
            var wrapper = new CameraCallback(inner);

            Assert.EndsWith("PreCullOrderTests.Named", CallbackOrder.Describe(wrapper));
        }

        private static void Named(object camera) { }
    }
}
