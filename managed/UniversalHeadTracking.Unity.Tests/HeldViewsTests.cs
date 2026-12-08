// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    // HeldViews driven the way a clean [[scope]] drives it around a game method between renders
    // with hold = "frame" (Scopes' prefix lifts, its finalizer puts back).
    public class HeldViewsTests
    {
        // A camera's view: the one its transform gives, unless a view is set over it.
        private sealed class Cam
        {
            public string Set;
            public bool Gone;
            public bool Held = true;
            public string View => Set ?? "clean";
        }

        private readonly HeldViews<Cam, string> _views = new HeldViews<Cam, string>();

        private List<KeyValuePair<Cam, string>> Lift(params Cam[] held) =>
            _views.Lift(held, c => c.Gone, c =>
            {
                string v = c.View;
                c.Set = null;
                return v;
            });

        private void PutBack(List<KeyValuePair<Cam, string>> lifted) =>
            _views.PutBack(lifted, c => !c.Gone && c.Held, (c, v) => c.Set = v);

        [Fact]
        public void A_method_in_a_clean_scope_projects_through_the_clean_view_and_the_held_view_is_back_after()
        {
            Cam cam = new Cam { Set = "tracked" };

            List<KeyValuePair<Cam, string>> lifted = Lift(cam);
            Assert.Equal("clean", cam.View);
            PutBack(lifted);

            Assert.Equal("tracked", cam.View);
        }

        [Fact]
        public void With_nothing_held_nothing_is_lifted_and_the_next_scope_still_lifts()
        {
            Assert.Null(Lift());
            Assert.Null(Lift(new Cam { Set = "tracked", Gone = true }));

            Cam cam = new Cam { Set = "tracked" };
            Assert.NotNull(Lift(cam));
            Assert.Equal("clean", cam.View);
        }

        [Fact]
        public void A_camera_the_rig_lets_go_of_during_the_method_keeps_what_it_has()
        {
            Cam released = new Cam { Set = "tracked" };
            Cam destroyed = new Cam { Set = "tracked" };
            List<KeyValuePair<Cam, string>> lifted = Lift(released, destroyed);
            released.Held = false;
            destroyed.Gone = true;

            PutBack(lifted);

            Assert.Equal("clean", released.View);
            Assert.Null(destroyed.Set);
        }

        [Fact]
        public void A_scope_inside_another_leaves_the_view_following_the_transform_until_the_outer_one_ends()
        {
            Cam cam = new Cam { Set = "tracked" };

            List<KeyValuePair<Cam, string>> outer = Lift(cam);
            Assert.Null(Lift(cam));
            Assert.Null(cam.Set);
            PutBack(outer);

            Assert.Equal("tracked", cam.View);
        }

        [Fact]
        public void After_a_scope_ends_the_next_one_lifts_again()
        {
            Cam cam = new Cam { Set = "tracked" };
            List<KeyValuePair<Cam, string>> lifted = Lift(cam);
            Assert.True(_views.Lifted);
            PutBack(lifted);
            Assert.False(_views.Lifted);

            Assert.NotNull(Lift(cam));
            Assert.Equal("clean", cam.View);
        }
    }
}
