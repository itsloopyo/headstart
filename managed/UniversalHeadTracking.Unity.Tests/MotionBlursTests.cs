// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Linq;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class MotionBlursTests
    {
        private class RenderTexture { }

        // As Amplify Motion has them: Firewatch's camera has a class made from this one.
        private class Amplify
        {
            private void OnRenderImage(RenderTexture from, RenderTexture to) => PostProcess(from, to);
            public void PostProcess(RenderTexture from, RenderTexture to) { }
        }

        private class Standard
        {
            private void OnRenderImage(RenderTexture from, RenderTexture to) { }
        }

        private static string[] Found(Dictionary<string, Type> game) =>
            MotionBlurs.In(name => game.TryGetValue(name, out Type t) ? t : null).Select(m => m.DeclaringType.Name + "." + m.Name).ToArray();

        [Fact]
        public void The_blur_on_a_games_camera_is_found_by_its_class()
        {
            Assert.Equal(new[] { "Amplify.PostProcess" }, Found(new Dictionary<string, Type> { { "AmplifyMotionEffectBase", typeof(Amplify) } }));
            Assert.Equal(new[] { "Standard.OnRenderImage", "Standard.OnRenderImage" }, Found(new Dictionary<string, Type>
            {
                { "UnityStandardAssets.ImageEffects.CameraMotionBlur", typeof(Standard) },
                { "UnityStandardAssets.ImageEffects.MotionBlur", typeof(Standard) },
            }));
            Assert.Empty(Found(new Dictionary<string, Type>()));
        }

        // As Tacoma has it.
        private class Renamed
        {
            private void On_RenderImage(RenderTexture from, RenderTexture to) { }
        }

        private class Tacomas : Renamed
        {
            private void OnRenderImage(RenderTexture from, RenderTexture to) { }
        }

        private class OfAnotherKind
        {
            private void OnRenderImage(int frame) { }
        }

        [Fact]
        public void The_ones_with_no_namespace_are_found()
        {
            Assert.Equal(new[] { "Standard.OnRenderImage", "Standard.OnRenderImage" }, Found(new Dictionary<string, Type> { { "CameraMotionBlur", typeof(Standard) }, { "MotionBlur", typeof(Standard) } }));
        }

        [Fact]
        public void Tacoma_blurs_with_its_own_and_not_with_the_one_it_is_made_from()
        {
            Assert.Equal(new[] { "Tacomas.OnRenderImage" }, Found(new Dictionary<string, Type> { { "UnityStandardAssets.ImageEffects.CameraMotionBlur", typeof(Renamed) }, { "TacCameraMotionBlur", typeof(Tacomas) } }));
        }

        [Fact]
        public void A_class_that_blurs_nothing_is_left_alone_and_3D_goes_on()
        {
            Assert.Empty(Found(new Dictionary<string, Type>
            {
                { "UnityStandardAssets.ImageEffects.CameraMotionBlur", typeof(Renamed) },
                { "MotionBlur", typeof(OfAnotherKind) },
            }));
        }
    }
}
