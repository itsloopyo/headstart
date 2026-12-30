// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    // Wobbly Life in VR stayed where play had begun while the character walked away: an image effect's camera was put
    // back with a view matrix set on it, over a difference of rounding, and no longer went with its transform (2026-12-30).
    public class OwnMatrixTests
    {
        private sealed class Cam
        {
            public float At;
            public float? Set;
            public float View => Set ?? At;
        }

        private readonly Cam _camera = new Cam { At = 10f };
        private readonly OwnMatrix<Cam, float> _view = new OwnMatrix<Cam, float>(c => c.View, (c, v) => c.Set = v, c => c.Set = null, (a, b) => a == b);

        // Moved for an effect, and back to within a rounding.
        private void RunEffect()
        {
            OwnMatrix<Cam, float>.Kept before = _view.Read(_camera);
            float at = _camera.At;
            _camera.At = 50f;
            _camera.Set = 50f;
            _camera.At = at + 0.00001f;
            _view.PutBack(_camera, before);
        }

        [Fact]
        public void A_camera_that_goes_with_its_transform_still_does_after_an_effect()
        {
            RunEffect();
            _camera.At = 20f;
            Assert.Equal(20f, _camera.View);
        }

        [Fact]
        public void A_matrix_the_game_set_is_back_after_an_effect()
        {
            _camera.Set = 3f;
            RunEffect();
            _camera.At = 20f;
            Assert.Equal(3f, _camera.View);
        }

        [Fact]
        public void Reading_changes_nothing()
        {
            _view.Read(_camera);
            Assert.Null(_camera.Set);
            _camera.Set = 3f;
            _view.Read(_camera);
            Assert.Equal(3f, _camera.Set);
        }
    }
}
