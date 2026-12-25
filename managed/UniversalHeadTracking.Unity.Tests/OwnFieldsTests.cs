// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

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

        [Fact]
        public void A_field_is_found_in_the_type_or_one_it_derives_from()
        {
            Assert.Equal(typeof(Clouds), OwnFields.Find(typeof(CloudsOnCamera), "_seen").DeclaringType);
            Assert.NotNull(OwnFields.Find(typeof(CloudsOnCamera), "Shared"));
            Assert.Null(OwnFields.Find(typeof(CloudsOnCamera), "_none"));
        }
    }
}
