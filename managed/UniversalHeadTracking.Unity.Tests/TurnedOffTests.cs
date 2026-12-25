// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;
using UniversalHeadTracking.Unity.Profiles;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    [Collection("MemberPath statics")]
    public class TurnedOffTests
    {
        private sealed class Effect : ISwitch
        {
            public object Thing => this;
            public string Name => "Main Camera";
            public bool On { get; set; } = true;
        }

        // $camera is there only while the camera is on, as Unity's Camera.main is.
        private sealed class Roots : IPathRoots
        {
            public object Found;

            public bool TryGetRoot(string name, out object value)
            {
                value = Found;
                return value != null;
            }
        }

        private readonly Effect _effect = new Effect();
        private readonly Roots _roots = new Roots();
        private readonly TurnedOff _without;

        public TurnedOffTests()
        {
            _roots.Found = _effect;
            _without = new TurnedOff(new List<MemberPath> { MemberPath.Parse("$camera") }, "3d", "[stereo] without", "while both eyes are drawn", _roots, new TypeIndex(), v => v as ISwitch);
        }

        // Green Hell's own scaling of its picture came back on when a headset dropped out and was there again within a
        // frame or two, and the eyes showed what was left in their textures: Camera.main was null by the time it was
        // asked for, as the scene's cameras had been turned off (seen on 2026-12-25).
        [Fact]
        public void What_was_found_while_the_camera_was_on_is_turned_off_once_it_is_not()
        {
            _without.Find();
            _roots.Found = null;
            _without.Hold();
            Assert.False(_effect.On);
        }

        [Fact]
        public void It_is_off_again_after_VR_has_dropped_and_come_back()
        {
            Frame();
            Assert.Equal(1, _without.Restore());
            Assert.True(_effect.On);
            Frame();
            Assert.False(_effect.On);
        }

        [Fact]
        public void One_the_game_turns_back_on_is_turned_off_and_given_back_once()
        {
            Frame();
            _effect.On = true;
            Frame();
            Assert.False(_effect.On);
            Assert.Equal(1, _without.Restore());
        }

        [Fact]
        public void One_the_game_has_off_itself_stays_off()
        {
            _effect.On = false;
            Frame();
            Assert.Equal(0, _without.Restore());
            Assert.False(_effect.On);
        }

        [Fact]
        public void The_one_a_path_named_before_is_left_alone()
        {
            Frame();
            var next = new Effect();
            _roots.Found = next;
            _effect.On = true;
            Frame();
            Assert.True(_effect.On);
            Assert.False(next.On);
        }

        [Fact]
        public void What_has_no_switch_is_left_as_it_is()
        {
            _roots.Found = "a name";
            Frame();
            Assert.Equal(0, _without.Restore());
        }

        private void Frame()
        {
            _without.Find();
            _without.Hold();
        }
    }
}
