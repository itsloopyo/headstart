// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    // ElementOffset driven the way the Mono host drives a [reticle] canvas element each frame: the
    // game's Update, the aim in the host's LateUpdate (CanvasElement.ApplyNdcOffset), again just
    // before the canvases draw (Aim.Reapply), and off once the frame is drawn (Aim.AfterFrame)
    // unless [reticle] keep_between_frames, when it comes off only in Restore.
    public class ElementOffsetTests
    {
        private const float Left = -300f;

        // A RectTransform's anchoredPosition; Round stands in for a getter that does not give back
        // exactly the value set.
        private sealed class Element
        {
            public float X, Y;
            public Func<float, float> Round = v => v;
            public void Set(float x, float y)
            {
                X = Round(x);
                Y = Round(y);
            }
        }

        private sealed class Host
        {
            private readonly ElementOffset _offset = new ElementOffset();
            private readonly Element _e;
            private readonly bool _keep;
            public Host(Element e, bool keepBetweenFrames = false)
            {
                _e = e;
                _keep = keepBetweenFrames;
            }

            public void Apply(float dx)
            {
                _offset.Offset(_e.X, _e.Y, dx, 0f, out float x, out float y);
                _e.Set(x, y);
                _offset.Written(_e.X, _e.Y);
            }

            public void AfterFrame()
            {
                if (!_keep) Restore();
            }

            // CanvasElement.Restore: the aim stopped, or its point is behind the view.
            public void Restore()
            {
                if (_offset.TakeOff(_e.X, _e.Y, out float x, out float y)) _e.Set(x, y);
            }

            // One frame; returns where the element is drawn.
            public float Frame(float dx, Action gameUpdate = null)
            {
                gameUpdate?.Invoke();
                Apply(dx);
                Apply(dx);
                float drawn = _e.X;
                AfterFrame();
                return drawn;
            }
        }

        [Fact]
        public void A_game_that_keeps_the_crosshairs_place_and_writes_it_back_later_never_keeps_the_offset()
        {
            // A HUD that caches its crosshair's place while the head is turned (a lift ride, a
            // tween's start) and writes it back once the head is back at centre.
            Element e = new Element();
            Host host = new Host(e);
            float keptX = float.NaN, keptY = float.NaN;
            for (int frame = 0; frame < 30; frame++)
            {
                float dx = frame < 10 ? Left : 0f;
                Action game = null;
                if (frame == 5) game = () => { keptX = e.X; keptY = e.Y; };
                if (frame == 20) game = () => e.Set(keptX, keptY);
                float drawn = host.Frame(dx, game);
                Assert.Equal(dx, drawn);
                Assert.Equal(0f, e.X);
            }
        }

        [Fact]
        public void Kept_between_frames_the_element_carries_this_frames_move_alone_and_comes_back_with_the_head()
        {
            // [reticle] keep_between_frames: between frames the element stands at the last frame's move,
            // never at the game's bare place, and the moves never add up.
            Element e = new Element { X = 0f, Y = -50f };
            Host host = new Host(e, keepBetweenFrames: true);
            for (int frame = 0; frame < 30; frame++)
            {
                float dx = frame < 10 ? Left : frame < 20 ? Left * 0.5f : 0f;
                float before = e.X;
                float drawn = host.Frame(dx);
                Assert.Equal(dx, drawn);
                Assert.Equal(dx, e.X);
                if (frame > 0 && frame != 10 && frame != 20) Assert.Equal(dx, before);
                Assert.Equal(-50f, e.Y);
            }
        }

        [Fact]
        public void Kept_between_frames_the_element_goes_back_to_the_games_place_when_the_aim_stops()
        {
            Element e = new Element { X = 10f, Y = -50f };
            Host host = new Host(e, keepBetweenFrames: true);
            for (int frame = 0; frame < 10; frame++) host.Frame(Left);
            Assert.Equal(10f + Left, e.X);
            host.Restore();
            Assert.Equal(10f, e.X);
            Assert.Equal(-50f, e.Y);
            host.Restore();
            Assert.Equal(10f, e.X);
            Assert.Equal(10f + Left, host.Frame(Left));
        }

        [Fact]
        public void Kept_between_frames_a_place_the_game_writes_stands_when_the_aim_stops()
        {
            Element e = new Element();
            Host host = new Host(e, keepBetweenFrames: true);
            for (int frame = 0; frame < 10; frame++) host.Frame(Left);
            e.Set(50f, 0f);
            host.Restore();
            Assert.Equal(50f, e.X);
            Assert.Equal(50f + Left, host.Frame(Left));
            host.Restore();
            Assert.Equal(50f, e.X);
        }

        [Fact]
        public void Kept_between_frames_a_write_near_the_moved_place_is_taken_with_the_offset_in_it()
        {
            // Why keep_between_frames is only for elements nothing writes between frames: a layout
            // pass that rewrites the moved place with a rounding difference makes the offset part
            // of the game's place, and Restore puts back that.
            Element e = new Element();
            Host host = new Host(e, keepBetweenFrames: true);
            host.Frame(Left);
            e.Set(e.X + 0.001f, e.Y);
            host.Frame(Left);
            host.Restore();
            Assert.Equal(Left + 0.001f, e.X, 3);
        }

        [Fact]
        public void A_game_that_tweens_the_crosshair_from_where_it_is_never_keeps_the_offset()
        {
            Element e = new Element();
            Host host = new Host(e);
            for (int frame = 0; frame < 30; frame++)
            {
                float dx = frame < 10 ? Left : 0f;
                float drawn = host.Frame(dx, () => e.Set(e.X + (0f - e.X) * 0.2f, e.Y));
                Assert.Equal(dx, drawn);
            }
            Assert.Equal(0f, e.X);
        }

        [Fact]
        public void A_getter_that_does_not_give_back_the_value_set_is_still_ours_and_comes_off()
        {
            Element e = new Element { Round = v => (float)Math.Round(v * 64f) / 64f };
            Host host = new Host(e);
            for (int frame = 0; frame < 20; frame++) host.Frame(frame < 10 ? Left * 1.0001f : 0f);
            Assert.Equal(0f, e.X);
            Assert.Equal(0f, host.Frame(0f));
        }

        [Fact]
        public void A_place_the_game_moves_the_crosshair_to_is_followed_and_kept()
        {
            Element e = new Element();
            Host host = new Host(e);
            for (int frame = 0; frame < 20; frame++)
            {
                float dx = frame < 10 ? Left : 0f;
                float drawn = host.Frame(dx, frame == 5 ? () => e.Set(50f, 0f) : (Action)null);
                Assert.Equal(frame < 5 ? dx : 50f + dx, drawn);
            }
            Assert.Equal(50f, e.X);
        }

        [Fact]
        public void A_game_write_after_the_aim_moved_it_stands_when_the_offset_comes_off()
        {
            Element e = new Element();
            ElementOffset offset = new ElementOffset();
            offset.Offset(e.X, e.Y, Left, 0f, out float x, out float y);
            e.Set(x, y);
            offset.Written(e.X, e.Y);
            e.Set(20f, 0f);
            Assert.False(offset.TakeOff(e.X, e.Y, out _, out _));
            Assert.Equal(20f, e.X);
        }

        [Fact]
        public void The_move_and_a_write_since_are_read_from_what_the_aim_wrote()
        {
            Element e = new Element { X = 10f, Y = -50f };
            ElementOffset offset = new ElementOffset();
            Assert.False(offset.MovedSince(e.X, e.Y));
            offset.Offset(e.X, e.Y, Left, 4f, out float x, out float y);
            e.Set(x, y);
            offset.Written(e.X, e.Y);
            Assert.Equal(Left, offset.MovedX);
            Assert.Equal(4f, offset.MovedY);
            Assert.Equal(10f + Left, offset.WrittenX);
            Assert.False(offset.MovedSince(e.X, e.Y));
            e.Set(10f, -50f);
            Assert.True(offset.MovedSince(e.X, e.Y));
            offset.TakeOff(e.X, e.Y, out _, out _);
            Assert.False(offset.MovedSince(e.X, e.Y));
        }
    }
}
