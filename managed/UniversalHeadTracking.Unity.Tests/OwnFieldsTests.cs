// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class OwnFieldsTests
    {
        // An effect that adds each picture to its last, and makes what it keeps that in the first time it runs.
        private class Clouds
        {
            private List<int> _seen;
            private int _frame;
            public string Shared = "the game's";

            public string Draw(int eye)
            {
                if (_seen == null) _seen = new List<int>();
                _seen.Add(eye);
                _frame++;
                return _frame + ": " + string.Join(" ", _seen);
            }
        }

        private sealed class CloudsOnCamera : Clouds { }

        private static OwnFields Second(object on)
        {
            var fields = new List<FieldInfo> { OwnFields.Find(on.GetType(), "_seen"), OwnFields.Find(on.GetType(), "_frame") };
            return new OwnFields(on, fields);
        }

        [Fact]
        public void Each_eye_goes_on_from_its_own_last_picture()
        {
            var clouds = new CloudsOnCamera();
            clouds.Draw(0);
            OwnFields right = Second(clouds);
            for (int i = 2; i < 5; i++)
            {
                Assert.StartsWith(i + ": 0 0", clouds.Draw(0));
                right.Swap();
                Assert.True(right.Put);
                clouds.Shared = "still one";
                Assert.DoesNotContain("0", clouds.Draw(1));
                right.Swap();
                Assert.False(right.Put);
            }
            Assert.Equal("5: 0 0 0 0 0", clouds.Draw(0));
            Assert.Equal("still one", clouds.Shared);
            right.Swap();
            Assert.Equal("4: 1 1 1 1", clouds.Draw(1));
        }

        [Fact]
        public void What_the_second_set_holds_is_told_for_it_to_be_let_go()
        {
            var clouds = new CloudsOnCamera();
            OwnFields right = Second(clouds);
            Assert.Equal(new object[] { null, 0 }, right.Values);
            right.Swap();
            clouds.Draw(1);
            right.Swap();
            Assert.Equal(new object[] { new List<int> { 1 }, 1 }, right.Values);
        }

        private sealed class Sky
        {
            public float[] Seen;
            public int View;
            public object Made = new object();
        }

        // With no view of its own the first place that Below Zero's right eye looked up was 0 / 0.
        [Fact]
        public void An_eye_can_go_on_from_the_others_view_without_sharing_its_picture()
        {
            var sky = new Sky { Seen = new float[1], View = 7 };
            var fields = new List<FieldInfo> { typeof(Sky).GetField("Seen"), typeof(Sky).GetField("View") };
            Assert.Equal(new object[] { null, 7 }, new OwnFields(sky, fields, true).Values);
            Assert.Equal(new object[] { null, 0 }, new OwnFields(sky, fields).Values);
        }

        // Below Zero drops its clouds after a dive and at another quality, and only the first eye drawn was told.
        [Fact]
        public void A_set_is_outdated_once_the_game_has_started_again()
        {
            var sky = new Sky();
            var fields = new List<FieldInfo> { typeof(Sky).GetField("View") };
            var restart = new List<FieldInfo> { typeof(Sky).GetField("Made") };
            var right = new OwnFields(sky, fields, true, restart);
            sky.View++;
            right.Swap();
            right.Swap();
            Assert.False(right.Outdated);
            sky.Made = new object();
            Assert.True(right.Outdated);
            Assert.False(new OwnFields(sky, fields, true, restart).Outdated);
            Assert.False(new OwnFields(sky, fields).Outdated);
        }

        // An effect that makes its meshes for the size of the picture, and makes them again whenever that is another.
        private sealed class Meter
        {
            public float Speed = 1f;
            private int _size;
            public int Made;

            public void Draw(int size)
            {
                if (_size == size) return;
                _size = size;
                Made++;
            }
        }

        private class Exposure
        {
            private readonly Meter _meter = new Meter();
            public DateTime Since = DateTime.MinValue;
            public Meter Meter => _meter;
        }

        private sealed class ExposureOnCamera : Exposure { }

        [Fact]
        public void What_is_made_for_the_size_of_a_picture_is_made_once_for_the_eyes_and_once_for_the_glass()
        {
            var on = new ExposureOnCamera();
            var into = new List<FieldInfo>();
            Type holder = OwnFields.Holder("Shop.Exposure._meter", name => name == "Shop.Exposure" ? typeof(ExposureOnCamera) : null, into, out Type from);
            Assert.Equal(typeof(Meter), holder);
            Assert.Equal(typeof(ExposureOnCamera), from);
            object meter = Assert.Single(into).GetValue(on);
            Assert.Same(on.Meter, meter);
            on.Meter.Speed = 3f;
            var glass = new OwnFields(meter, new List<FieldInfo> { OwnFields.Find(holder, "_size") });
            for (int frame = 0; frame < 5; frame++)
            {
                on.Meter.Draw(2000);
                on.Meter.Draw(2000);
                glass.Swap();
                on.Meter.Draw(1024);
                Assert.Equal(3f, on.Meter.Speed);
                glass.Swap();
            }
            Assert.Equal(2, on.Meter.Made);
        }

        [Fact]
        public void The_object_with_the_fields_is_found_from_the_longest_name_that_is_a_type()
        {
            Type Find(string name) => name == "Exposure" ? typeof(Exposure) : name == "Exposure.Meter" ? typeof(Meter) : null;
            var into = new List<FieldInfo>();
            Assert.Equal(typeof(Meter), OwnFields.Holder("Exposure.Meter", Find, into, out Type from));
            Assert.Equal(typeof(Meter), from);
            Assert.Empty(into);
            Assert.Null(OwnFields.Holder("Exposure._none", Find, into, out _));
            Assert.Null(OwnFields.Holder("Exposure.Since", Find, into, out _));
            Assert.Null(OwnFields.Holder("Nothing._meter", Find, into, out from));
            Assert.Null(from);
        }

        [Fact]
        public void A_field_is_found_in_the_type_or_one_it_derives_from()
        {
            Assert.Equal(typeof(Clouds), OwnFields.Find(typeof(CloudsOnCamera), "_seen").DeclaringType);
            Assert.NotNull(OwnFields.Find(typeof(CloudsOnCamera), "Shared"));
            Assert.Null(OwnFields.Find(typeof(CloudsOnCamera), "_none"));
        }
    }
}
