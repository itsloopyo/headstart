// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class LensDirtTests
    {
        private class Blended<T>
        {
            public T value;
        }

        // URP's and HDRP's, whose number is a property that one kind of parameter overrides.
        private class Parameter<T>
        {
            protected T Kept;

            public virtual T value { get => Kept; set => Kept = value; }
        }

        private sealed class AtLeast : Parameter<float>
        {
            public override float value { get => Kept; set => Kept = value < 0f ? 0f : value; }
        }

        private sealed class SecondStack
        {
            public Blended<float> dirtIntensity = new Blended<float> { value = 0.42f };
        }

        private sealed class Volume
        {
            public AtLeast dirtIntensity = new AtLeast { value = 50f };
        }

        private sealed class OnCamera
        {
            public float lensDirtIntensity = 0.5f;
        }

        [Fact]
        public void The_strength_is_found_taken_away_and_put_back_in_each_kind_of_bloom()
        {
            Check(new SecondStack(), "dirtIntensity", 0.42f);
            Check(new Volume(), "dirtIntensity", 50f);
            Check(new OnCamera(), "lensDirtIntensity", 0.5f);
        }

        [Fact]
        public void A_bloom_without_lens_dirt_is_left_alone()
        {
            Assert.Null(LensDirt.Of(typeof(OnCamera), "dirtIntensity"));
            Assert.Null(LensDirt.Of(null, "dirtIntensity"));
        }

        private static void Check(object bloom, string field, float strength)
        {
            LensDirt dirt = LensDirt.Of(bloom.GetType(), field);
            Assert.Equal(strength, dirt.Get(bloom));
            dirt.Set(bloom, 0f);
            Assert.Equal(0f, dirt.Get(bloom));
            dirt.Set(bloom, strength);
            Assert.Equal(strength, dirt.Get(bloom));
        }
    }
}
