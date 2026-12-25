// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class StackedHudsTests
    {
        private const int World = 1, UiAndOne = StackedHuds.UiLayer | 1 << 23;

        // Cameras by number: what each is, and what is stacked over it.
        private sealed class One
        {
            public Stacked Is;
            public int[] Over = new int[0];
            public bool Overlay, WithHead, Corner;
        }

        private sealed class Cameras : IStackedCameras<int>
        {
            public One[] All;
            public int Asked;

            public bool DrawnWithAnother(int c) => All[c].Overlay;
            public bool FillsView(int c) => !All[c].Corner;
            public IEnumerable<int> Over(int c) => All[c].Over;
            public Stacked Looks(int c) => All[c].Is;

            public bool GoesWithHead(int c)
            {
                Asked++;
                return All[c].WithHead;
            }
        }

        private static One Scene(params int[] over) => new One { Is = new Stacked { CullingMask = World }, Over = over };
        private static One Flat() => new One { Is = new Stacked { Orthographic = true, CullingMask = StackedHuds.UiLayer }, Overlay = true };
        private static One Ui() => new One { Is = new Stacked { CullingMask = StackedHuds.UiLayer }, Overlay = true };
        private static One Gun(int mask = World) => new One { Is = new Stacked { CullingMask = mask }, Overlay = true, WithHead = true };

        [Fact]
        public void Hud_is_what_shows_both_eyes_the_same()
        {
            // A pause menu with a layer of its own beside the UI's, and a camera that draws one layer of the world.
            Assert.True(StackedHuds.IsHud(new Stacked { CullingMask = UiAndOne }));
            Assert.False(StackedHuds.IsHud(new Stacked { CullingMask = World }));
            // The gun's with the UI layer on it, and prompts that stand in the world.
            Assert.False(StackedHuds.IsHud(new Stacked { GoesWithHead = true, CullingMask = UiAndOne }));
            // An orthographic one shows both eyes the same wherever it hangs.
            Assert.True(StackedHuds.IsHud(new Stacked { Orthographic = true, GoesWithHead = true, CullingMask = World }));
            // What it runs over the picture is the scene's.
            Assert.False(StackedHuds.IsHud(new Stacked { Post = true, CullingMask = UiAndOne }));
            Assert.False(StackedHuds.IsHud(new Stacked { Orthographic = true, Post = true, CullingMask = StackedHuds.UiLayer }));
        }

        [Fact]
        public void The_huds_over_the_scene_are_found_and_the_gun_is_not_one()
        {
            var of = new Cameras { All = new[] { Scene(1, 2, 3), Gun(), Ui(), Flat() } };
            Assert.Equal(new[] { 2, 3 }, StackedHuds.Among(new[] { 0, 1, 2, 3 }, of));
            // The gun was not asked whether it goes along: no HUD looks like it.
            Assert.Equal(2, of.Asked);
            of.All[1] = Gun(World | StackedHuds.UiLayer);
            Assert.Equal(new[] { 2, 3 }, StackedHuds.Among(new[] { 0, 1, 2, 3 }, of));
        }

        [Fact]
        public void Nothing_is_a_hud_until_something_with_depth_is_drawn()
        {
            One backdrop = Flat();
            backdrop.Overlay = false;
            backdrop.Over = new[] { 1, 2, 3 };
            var of = new Cameras { All = new[] { backdrop, Flat(), Gun(), Flat() } };
            Assert.Equal(new[] { 3 }, StackedHuds.Among(new[] { 0, 1, 2, 3 }, of));
            backdrop.Over = new[] { 1, 3 };
            Assert.Empty(StackedHuds.Among(new[] { 0, 1, 2, 3 }, of));
        }

        [Fact]
        public void A_map_in_a_corner_has_a_hud_of_its_own()
        {
            One map = Scene(3);
            map.Corner = true;
            Assert.Equal(new[] { 2 }, StackedHuds.Among(new[] { 0, 1, 2, 3 }, new Cameras { All = new[] { Scene(2), map, Flat(), Flat() } }));
        }

        [Fact]
        public void One_that_is_stacked_twice_is_one_hud()
        {
            Assert.Equal(new[] { 2 }, StackedHuds.Among(new[] { 0, 1, 2 }, new Cameras { All = new[] { Scene(2), Scene(2, 2), Flat() } }));
        }

        [Fact]
        public void What_urp_does_not_draw_to_the_screen_is_no_hud()
        {
            // What a stacked camera has in a stack of its own, from when it was none.
            One gun = Gun();
            gun.Over = new[] { 2 };
            Assert.Empty(StackedHuds.Among(new[] { 0, 1, 2 }, new Cameras { All = new[] { Scene(1), gun, Flat() } }));
            // One that draws into a texture.
            Assert.Equal(new[] { 2 }, StackedHuds.Among(new[] { 0, 2 }, new Cameras { All = new[] { Scene(1, 2), Flat(), Flat() } }));
        }
    }
}
