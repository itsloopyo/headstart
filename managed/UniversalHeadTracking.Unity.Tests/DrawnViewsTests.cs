// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    // Green Hell's sun rays turned the wrong way with the head: Unity runs OnRenderImage after onPostRender, where the
    // pose comes off, so the effect asked a straight camera where the sun is (seen 2026-12-27).
    public class DrawnViewsTests
    {
        private sealed class Cam
        {
            public string View = "straight";
        }

        private readonly Cam _camera = new Cam();
        private readonly DrawnViews<Cam, string> _views = new DrawnViews<Cam, string>(c => c.View, c => c.View, (c, v) => c.View = v, (c, v) => c.View = v);

        private void Draw(string pose)
        {
            _views.Starts(_camera);
            _camera.View = pose;
            _views.Ends(_camera);
            _camera.View = "straight";
        }

        [Fact]
        public void An_effect_after_the_render_sees_what_the_camera_drew_with()
        {
            Draw("turned");
            DrawnViews<Cam, string>.Shown shown = _views.PutOn(_camera);
            Assert.Equal("turned", _camera.View);
            Assert.True(_views.On(_camera));
            Assert.False(_views.On(new Cam()));
            _views.TakeOff(shown);
            Assert.Equal("straight", _camera.View);
            Assert.False(_views.On(_camera));
        }

        [Fact]
        public void Each_eye_has_its_own()
        {
            foreach (string eye in new[] { "left", "right" })
            {
                Draw(eye);
                DrawnViews<Cam, string>.Shown shown = _views.PutOn(_camera);
                Assert.Equal(eye, _camera.View);
                _views.TakeOff(shown);
            }
        }

        [Fact]
        public void An_effect_in_the_middle_of_the_next_render_does_not_get_the_last_ones()
        {
            Draw("last");
            _views.Starts(_camera);
            Assert.Null(_views.PutOn(_camera));
        }

        [Fact]
        public void An_effect_that_calls_its_base_puts_it_on_once()
        {
            Draw("turned");
            Assert.NotNull(_views.PutOn(_camera));
            Assert.Null(_views.PutOn(_camera));
            Assert.True(_views.On(_camera));
        }

        [Fact]
        public void A_camera_that_drew_without_the_pose_is_left_alone()
        {
            Assert.Null(_views.PutOn(_camera));
        }

        [Fact]
        public void A_camera_that_is_gone_is_forgotten()
        {
            Draw("turned");
            _views.Forget(c => c == _camera);
            Assert.Null(_views.PutOn(_camera));
        }

        [Fact]
        public void A_clean_scope_in_an_effect_gets_the_camera_as_the_game_has_it()
        {
            Draw("turned");
            DrawnViews<Cam, string>.Shown shown = _views.PutOn(_camera);
            DrawnViews<Cam, string>.Shown lifted = _views.Lift();
            Assert.Equal("straight", _camera.View);
            Assert.False(_views.On(_camera));
            _views.PutBack(lifted);
            Assert.Equal("turned", _camera.View);
            Assert.True(_views.On(_camera));
            _views.TakeOff(shown);
            Assert.Equal("straight", _camera.View);
            Assert.Null(_views.Lift());
        }

        // The second read takes the camera's view matrix off to see whether it is set.
        [Fact]
        public void What_an_effect_is_put_back_from_is_read_as_it_starts_and_not_at_the_renders_end()
        {
            int reads = 0;
            string back = null;
            var views = new DrawnViews<Cam, string>(c => c.View, c => "before " + ++reads, (c, v) => c.View = v, (c, v) => back = v);
            views.Ends(_camera);
            Assert.Equal(0, reads);
            views.TakeOff(views.PutOn(_camera));
            Assert.Equal(1, reads);
            Assert.Equal("before 1", back);
        }

        [Fact]
        public void A_throw_while_it_goes_on_leaves_none_on()
        {
            var views = new DrawnViews<Cam, string>(c => c.View, c => c.View,
                (c, v) =>
                {
                    c.View = "half";
                    throw new InvalidOperationException();
                },
                (c, v) => c.View = v);
            views.Ends(_camera);
            Assert.Throws<InvalidOperationException>(() => views.PutOn(_camera));
            Assert.Equal("straight", _camera.View);
            Assert.False(views.On(_camera));
        }
    }
}
