// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class WaitingCallsTests
    {
        private readonly WaitingCalls<string> _calls = new WaitingCalls<string> { Wait = true };
        private readonly List<string> _ran = new List<string>();

        [Fact]
        public void A_kept_call_runs_for_each_eye_and_not_again_as_the_frame_ends()
        {
            Assert.True(_calls.Keep("fog"));
            _calls.Run(_ran.Add);
            _calls.Run(_ran.Add);
            _calls.Finish(_ran.Add);
            Assert.Equal(new[] { "fog", "fog" }, _ran);
        }

        // PEAK's fog stood still for as long as something else of the game's threw before its cameras drew (review of 2026-12-24).
        [Fact]
        public void A_call_no_eye_was_drawn_for_runs_once_as_the_frame_ends()
        {
            _calls.Keep("fog");
            _calls.Finish(_ran.Add);
            _calls.Finish(_ran.Add);
            Assert.Equal(new[] { "fog" }, _ran);
        }

        [Fact]
        public void The_next_frame_starts_with_none()
        {
            _calls.Keep("fog");
            _calls.Run(_ran.Add);
            _calls.Finish(_ran.Add);
            _calls.Run(_ran.Add);
            Assert.Single(_ran);
        }

        [Fact]
        public void One_kept_after_the_eyes_were_drawn_runs_alone()
        {
            _calls.Keep("fog");
            _calls.Run(_ran.Add);
            _calls.Keep("portal");
            _calls.Finish(_ran.Add);
            Assert.Equal(new[] { "fog", "portal" }, _ran);
        }

        [Fact]
        public void A_call_made_by_a_kept_one_is_the_games_own()
        {
            _calls.Keep("portal");
            _calls.Run(c => Assert.False(_calls.Keep(c)));
        }

        [Fact]
        public void None_is_kept_while_nothing_waits()
        {
            _calls.Wait = false;
            Assert.False(_calls.Keep("fog"));
        }

        // Green Hell's grass is drawn for the player's camera by name, and Unity had none of it left when that camera
        // drew the right half of a 3D picture (seen on 2026-12-25).
        [Fact]
        public void One_to_repeat_runs_as_the_game_makes_it_and_once_more_when_asked()
        {
            _calls.Wait = false;
            _calls.Repeat = true;
            Assert.False(_calls.Keep("grass"));
            Assert.True(_calls.Any);
            _calls.Run(_ran.Add);
            _calls.Finish(_ran.Add);
            Assert.Equal(new[] { "grass" }, _ran);
            Assert.False(_calls.Any);
        }

        [Fact]
        public void One_to_repeat_in_a_frame_with_no_second_eye_does_not_run_again()
        {
            _calls.Wait = false;
            _calls.Repeat = true;
            _calls.Keep("grass");
            _calls.Finish(_ran.Add);
            Assert.Empty(_ran);
        }

        [Fact]
        public void What_one_throws_leaves_none_behind()
        {
            _calls.Keep("fog");
            Assert.Throws<InvalidOperationException>(() => _calls.Finish(_ => throw new InvalidOperationException()));
            _calls.Finish(_ran.Add);
            Assert.Empty(_ran);
            Assert.True(_calls.Keep("fog"));
        }
    }
}
