// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class ResidentDrawerTests
    {
        // Unity's own, as Unity 6000.3 has it: the step is private.
        private static class Drawer
        {
            public static int Steps;

            private static void PostPostLateUpdateStatic() => Steps++;
        }

        private static class OtherDrawer
        {
            private static void PostPostLateUpdateStatic(int frame) => throw new InvalidOperationException(frame.ToString());
        }

        [Fact]
        public void Every_call_runs_the_drawers_own_step()
        {
            Action refresh = ResidentDrawer.Refresher(typeof(Drawer));
            refresh();
            refresh();
            Assert.Equal(2, Drawer.Steps);
        }

        [Fact]
        public void A_Unity_without_the_drawer_or_with_another_step_has_nothing_to_run()
        {
            Assert.Null(ResidentDrawer.Refresher(null));
            Assert.Null(ResidentDrawer.Refresher(typeof(OtherDrawer)));
        }
    }
}
