// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class LightHistoryTests
    {
        private class Light
        {
            public bool TemporalSampling = true;
            public bool MapToLDR = true;
            public float DitherSpeed = 0.625f;
            private bool TemporalFirst = true;
            private float currentDitherOffset;
            public object Kept;
            public bool Mixed, OntoScreen;
            public float Grain;

            // How Hx Volumetric Lighting goes about it.
            private void OnPreCull()
            {
                Kept = TemporalSampling ? Kept ?? new object() : null;
                if (TemporalSampling)
                {
                    currentDitherOffset += DitherSpeed;
                    if (currentDitherOffset > 1f) currentDitherOffset -= 1f;
                    Grain = currentDitherOffset;
                }
                Mixed = TemporalSampling && !TemporalFirst;
                OntoScreen = MapToLDR && Kept == null;
                TemporalFirst = !TemporalSampling;
            }
        }

        private class OfAnotherKind
        {
            private void OnPreCull() { }
        }

        private class WithoutGrain
        {
            private bool TemporalFirst = false;
            public bool Mixed;

            private void OnPreCull() => Mixed = !TemporalFirst;
        }

        private static LightHistory In(Type light) => LightHistory.Of(name => name == "HxVolumetricCamera" ? light : null);

        [Fact]
        public void Each_eyes_light_is_mixed_with_none_and_stays_off_the_screen()
        {
            var light = new Light();
            LightHistory history = In(typeof(Light));
            for (int eye = 0; eye < 4; eye++)
            {
                history.Restart(light);
                history.Before.Invoke(light, null);
                Assert.False(light.Mixed);
                Assert.False(light.OntoScreen);
                Assert.Equal(0f, light.Grain);
            }
            history.Before.Invoke(light, null);
            Assert.True(light.Mixed);
        }

        [Fact]
        public void One_that_takes_no_steps_in_its_grain_is_mixed_with_none_too()
        {
            var light = new WithoutGrain();
            LightHistory history = In(typeof(WithoutGrain));
            history.Restart(light);
            history.Before.Invoke(light, null);
            Assert.False(light.Mixed);
        }

        [Fact]
        public void A_game_without_it_is_left_alone()
        {
            Assert.Null(In(null));
            Assert.Null(In(typeof(OfAnotherKind)));
        }
    }
}
