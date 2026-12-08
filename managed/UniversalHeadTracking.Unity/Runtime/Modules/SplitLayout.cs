// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;

namespace UniversalHeadTracking.Unity.Runtime.Modules
{
    /// <summary>A part of the screen in viewport units: 0 to 1, y up from the bottom, as Camera.rect takes it.</summary>
    public struct ScreenCell
    {
        public float X, Y, Width, Height;

        public ScreenCell(float x, float y, float width, float height)
        {
            X = x;
            Y = y;
            Width = width;
            Height = height;
        }
    }

    /// <summary>
    /// How a screen is shared between local players, with no Unity in it so the test project
    /// compiles it. The screen is cut into a grid whose cells come nearest 16:9, numbered left to
    /// right from the top row. Cells the players leave over sit together at the end of the bottom
    /// row and are handed out as one, for the game's own view.
    /// </summary>
    public static class SplitLayout
    {
        public const float IdealAspect = 16f / 9f;

        // What a cell nobody plays in costs, against how far the cells' shape is from 16:9
        // (the natural log of the ratio). Three players on a 16:9 screen take a 2x2 grid with
        // the game's view in the fourth cell rather than three columns of 0.59:1.
        public const float EmptyCellCost = 0.5f;

        // A first-person view squeezed into a tall cell or stretched along a wide one keeps its
        // horizontal angle until the vertical one leaves these bounds.
        public const float MinVerticalFov = 35f;
        public const float MaxVerticalFov = 90f;

        public static void Grid(int players, float screenAspect, out int rows, out int columns)
        {
            if (players < 1) throw new ArgumentOutOfRangeException(nameof(players), players, "a split needs a player");
            if (!(screenAspect > 0)) throw new ArgumentOutOfRangeException(nameof(screenAspect), screenAspect, "the screen has no shape");
            rows = 1;
            columns = players;
            float best = float.MaxValue;
            for (int r = 1; r <= players; r++)
            {
                int c = (players + r - 1) / r;
                int empty = r * c - players;
                // Every empty cell in the bottom row, where one view can cover them.
                if (empty >= c) continue;
                float cell = screenAspect * r / c;
                float score = Math.Abs((float)Math.Log(cell / IdealAspect)) + EmptyCellCost * empty;
                // A tie goes to more rows: wide views over tall ones.
                if (score <= best + 1e-4f)
                {
                    best = score;
                    rows = r;
                    columns = c;
                }
            }
        }

        /// <summary>
        /// One cell per player, and the cell the players leave over (the rest of the bottom
        /// row), if any.
        /// </summary>
        public static ScreenCell[] Cells(int players, float screenAspect, out bool hasSpare, out ScreenCell spare)
        {
            Grid(players, screenAspect, out int rows, out int columns);
            float w = 1f / columns;
            float h = 1f / rows;
            var cells = new ScreenCell[players];
            for (int i = 0; i < players; i++)
            {
                int row = i / columns;
                int column = i % columns;
                cells[i] = new ScreenCell(column * w, 1f - (row + 1) * h, w, h);
            }
            int empty = rows * columns - players;
            hasSpare = empty > 0;
            spare = hasSpare ? new ScreenCell((columns - empty) * w, 0f, empty * w, h) : default(ScreenCell);
            return cells;
        }

        /// <summary>
        /// The vertical field of view that gives a cell of this shape the horizontal angle a 16:9
        /// view has at <paramref name="verticalAt16By9"/>, kept within the vertical bounds.
        /// Degrees.
        /// </summary>
        public static float VerticalFov(float verticalAt16By9, float cellAspect)
        {
            double halfTan = Math.Tan(verticalAt16By9 * 0.5 * Math.PI / 180.0) * IdealAspect / cellAspect;
            float vertical = (float)(2.0 * Math.Atan(halfTan) * 180.0 / Math.PI);
            return Math.Max(MinVerticalFov, Math.Min(MaxVerticalFov, vertical));
        }
    }
}
