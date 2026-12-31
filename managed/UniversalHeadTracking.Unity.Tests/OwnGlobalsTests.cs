// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class OwnGlobalsTests
    {
        private readonly Dictionary<string, object> _shaders = new Dictionary<string, object> { { "_CloudTex", null } };
        private readonly HashSet<object> _destroyed = new HashSet<object>();

        private readonly List<string> _never = new List<string>();

        private OwnGlobals Second() => new OwnGlobals(new List<string> { "_CloudTex" }, n => _shaders[n], (n, v) => _shaders[n] = v, v => v == null || _destroyed.Contains(v), _never.Add);

        // Below Zero's clouds: each picture goes on from the one that all shaders have, and is left there for the next.
        private string Draw(string eye)
        {
            object last = _shaders["_CloudTex"];
            _shaders["_CloudTex"] = eye;
            return (string)last;
        }

        [Fact]
        public void Each_eye_reads_the_last_picture_it_drew_itself()
        {
            OwnGlobals right = Second();
            for (int i = 0; i < 4; i++)
            {
                string left = Draw("left " + i);
                right.Take();
                string other = Draw("right " + i);
                right.GiveBack(true);
                Assert.Equal("left " + i, _shaders["_CloudTex"]);
                if (i == 0) continue;
                Assert.Equal("left " + (i - 1), left);
                Assert.Equal("right " + (i - 1), other);
            }
        }

        [Fact]
        public void An_eye_that_drew_none_or_whose_texture_is_gone_starts_from_the_games()
        {
            OwnGlobals right = Second();
            Draw("left");
            right.Take();
            right.GiveBack(true);
            Draw("left again");
            right.Take();
            Assert.Equal("left again", Draw("right"));
            right.GiveBack(true);
            _destroyed.Add("right");
            right.Take();
            Assert.Equal("left again", _shaders["_CloudTex"]);
            right.GiveBack(true);
            right.GiveBack(true);
            Assert.Equal("left again", _shaders["_CloudTex"]);
        }

        [Fact]
        public void An_eye_that_starts_again_reads_the_picture_the_left_eye_has_just_drawn()
        {
            OwnGlobals right = Second();
            right.Take();
            Draw("from before the dive");
            right.GiveBack(true);
            Draw("left");
            right.Clear();
            right.Take();
            Assert.Equal("left", Draw("right"));
        }

        [Fact]
        public void A_name_that_is_never_a_texture_is_told_once_and_not_while_nothing_draws()
        {
            OwnGlobals right = Second();
            void Pictures(int count, bool drew)
            {
                for (int i = 0; i < count; i++)
                {
                    right.Take();
                    right.GiveBack(drew);
                }
            }
            Pictures(500, false);
            Pictures(99, true);
            Assert.Empty(_never);
            Pictures(500, true);
            Assert.Equal("_CloudTex", Assert.Single(_never));

            _never.Clear();
            right = Second();
            right.Take();
            Draw("right");
            right.GiveBack(true);
            Pictures(500, true);
            Assert.Empty(_never);
        }
    }
}
