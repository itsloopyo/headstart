// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using UniversalHeadTracking.Unity.Runtime;
using UniversalHeadTracking.Unity.Runtime.Modules;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class SplitLayoutTests
    {
        private const float Wide = 16f / 9f;
        private const float SuperWide = 32f / 9f;

        [Theory]
        [InlineData(1, Wide, 1, 1)]
        [InlineData(2, Wide, 2, 1)]
        [InlineData(2, SuperWide, 1, 2)]
        [InlineData(3, Wide, 2, 2)]
        [InlineData(3, SuperWide, 1, 3)]
        [InlineData(4, Wide, 2, 2)]
        [InlineData(6, Wide, 3, 2)]
        [InlineData(8, Wide, 3, 3)]
        public void The_grid_comes_nearest_sixteen_by_nine_cells(int players, float aspect, int rows, int columns)
        {
            SplitLayout.Grid(players, aspect, out int r, out int c);
            Assert.Equal(rows, r);
            Assert.Equal(columns, c);
        }

        [Fact]
        public void Players_read_left_to_right_from_the_top_and_the_rest_of_the_bottom_row_is_spare()
        {
            ScreenCell[] cells = SplitLayout.Cells(3, Wide, out bool hasSpare, out ScreenCell spare);
            Assert.Equal(3, cells.Length);
            Same(new ScreenCell(0f, 0.5f, 0.5f, 0.5f), cells[0]);
            Same(new ScreenCell(0.5f, 0.5f, 0.5f, 0.5f), cells[1]);
            Same(new ScreenCell(0f, 0f, 0.5f, 0.5f), cells[2]);
            Assert.True(hasSpare);
            Same(new ScreenCell(0.5f, 0f, 0.5f, 0.5f), spare);
        }

        [Fact]
        public void Two_spare_cells_are_handed_out_as_one()
        {
            SplitLayout.Cells(7, Wide, out bool hasSpare, out ScreenCell spare);
            Assert.True(hasSpare);
            Same(new ScreenCell(1f / 3f, 0f, 2f / 3f, 1f / 3f), spare);
        }

        [Fact]
        public void A_full_grid_has_nothing_spare()
        {
            SplitLayout.Cells(4, Wide, out bool hasSpare, out ScreenCell _);
            Assert.False(hasSpare);
        }

        [Fact]
        public void A_view_keeps_its_horizontal_angle_within_the_vertical_bounds()
        {
            Assert.Equal(70f, SplitLayout.VerticalFov(70f, Wide), 3);
            // A 16:9 view at 70 degrees vertical is 121.7 horizontal; an 8:9 cell keeps that
            // only past the vertical bound.
            Assert.Equal(SplitLayout.MaxVerticalFov, SplitLayout.VerticalFov(70f, Wide / 2f), 3);
            Assert.Equal(SplitLayout.MinVerticalFov, SplitLayout.VerticalFov(70f, Wide * 4f), 3);
            Assert.Equal(38.6f, SplitLayout.VerticalFov(70f, SuperWide), 1);
        }

        private static void Same(ScreenCell expected, ScreenCell actual)
        {
            Assert.Equal(expected.X, actual.X, 4);
            Assert.Equal(expected.Y, actual.Y, 4);
            Assert.Equal(expected.Width, actual.Width, 4);
            Assert.Equal(expected.Height, actual.Height, 4);
        }
    }
}
