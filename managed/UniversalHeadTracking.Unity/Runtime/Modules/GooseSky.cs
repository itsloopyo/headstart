// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime.Modules
{
    /// <summary>
    /// A sky for the goose's own view (untitled-goose-game-headtracking FirstPerson/Sky.cs). The
    /// game's camera looks down at the ground and never shows one: above the horizon there is
    /// only the camera's fill colour. Drawn in the game's manner, flat and soft: the fill colour
    /// at the horizon, so the far ground still fades into it, rising to a pale blue, with a few
    /// chunky low-polygon clouds. Built in code, centred on the eye, drawn before everything
    /// else so the world covers it, and switched on only while a first-person view renders.
    /// </summary>
    internal sealed class GooseSky
    {
        // Inside the first-person far clip plane.
        internal const float Radius = 300f;
        private const float CloudDriftDegreesPerSecond = 0.25f;
        // Unity draws this queue first, before opaque geometry.
        private const int BackgroundQueue = 1000;
        private const int CloudSegments = 8;
        private const int CloudRings = 4;
        // Clouds sit a little inside the dome, so the dome is never drawn over one.
        private const float CloudDistance = Radius * 0.9f;
        private const float LumpHeightToWidth = 0.55f;
        private const int DomeSegments = 24;

        // The lumps of one cloud, as fractions of its width: where each sits along it, and its radius.
        private static readonly float[] LumpOffset = { -0.34f, -0.1f, 0.14f, 0.36f };
        private static readonly float[] LumpRadius = { 0.22f, 0.32f, 0.27f, 0.18f };
        // Elevation in degrees, and how far from the horizon colour to the zenith colour.
        private static readonly float[] BandElevation = { -90f, 0f, 5f, 14f, 32f, 90f };
        private static readonly float[] BandBlend = { 0f, 0f, 0.45f, 0.8f, 1f, 1f };

        private static readonly Color Zenith = new Color(0.72f, 0.89f, 0.96f, 1f);
        private static readonly Color CloudTop = new Color(1f, 1f, 1f, 1f);
        private static readonly Color CloudBase = new Color(0.86f, 0.92f, 0.95f, 1f);
        // No camera's fill colour, so the first Show paints the dome.
        private static readonly Color NoHorizon = new Color(-1f, -1f, -1f, 1f);

        // Azimuth and elevation in degrees, width in degrees of arc.
        private static readonly float[][] Clouds =
        {
            new[] { 12f, 16f, 20f }, new[] { 58f, 27f, 14f }, new[] { 97f, 13f, 24f },
            new[] { 141f, 22f, 16f }, new[] { 183f, 33f, 12f }, new[] { 214f, 15f, 22f },
            new[] { 262f, 24f, 15f }, new[] { 301f, 12f, 18f }, new[] { 338f, 30f, 13f },
        };

        private GameObject _object;
        private MeshRenderer _renderer;
        private Mesh _mesh;
        private Color[] _colors;
        private Color _horizon;

        public void Show(Camera camera)
        {
            if (_object == null) Build();
            Color horizon = camera.backgroundColor;
            if (horizon != _horizon) PaintDome(horizon);
            _object.transform.position = camera.transform.position;
            _object.transform.rotation = Quaternion.Euler(0f, Time.time * CloudDriftDegreesPerSecond, 0f);
            _renderer.enabled = true;
        }

        public void Hide()
        {
            if (_renderer != null) _renderer.enabled = false;
        }

        public void Dispose()
        {
            if (_object != null) UnityEngine.Object.Destroy(_object);
            _object = null;
            _renderer = null;
        }

        private void Build()
        {
            Shader shader = Shader.Find("Sprites/Default");
            if (shader == null) throw new InvalidOperationException("The game has no Sprites/Default shader to draw the sky with.");
            var vertices = new List<Vector3>();
            var colors = new List<Color>();
            var triangles = new List<int>();
            AddDome(vertices, colors, triangles);
            foreach (float[] cloud in Clouds) AddCloud(vertices, colors, triangles, cloud[0], cloud[1], cloud[2]);

            _mesh = new Mesh();
            _mesh.vertices = vertices.ToArray();
            _colors = colors.ToArray();
            _mesh.colors = _colors;
            _mesh.triangles = triangles.ToArray();
            _mesh.RecalculateBounds();

            _object = new GameObject("Headstart goose sky");
            UnityEngine.Object.DontDestroyOnLoad(_object);
            _object.AddComponent<MeshFilter>().sharedMesh = _mesh;
            _renderer = _object.AddComponent<MeshRenderer>();
            _renderer.sharedMaterial = new Material(shader) { renderQueue = BackgroundQueue };
            _renderer.shadowCastingMode = UnityEngine.Rendering.ShadowCastingMode.Off;
            _renderer.enabled = false;
            _horizon = NoHorizon;
        }

        private static void AddDome(List<Vector3> vertices, List<Color> colors, List<int> triangles)
        {
            for (int band = 0; band < BandElevation.Length; band++)
            {
                double elevation = BandElevation[band] * Math.PI / 180.0;
                for (int segment = 0; segment <= DomeSegments; segment++)
                {
                    vertices.Add(OnSphere(segment * 2.0 * Math.PI / DomeSegments, elevation) * Radius);
                    colors.Add(default(Color));
                }
            }
            AddGrid(triangles, 0, BandElevation.Length, DomeSegments + 1);
        }

        private void PaintDome(Color horizon)
        {
            _horizon = horizon;
            for (int band = 0; band < BandElevation.Length; band++)
            {
                Color color = Color.Lerp(horizon, Zenith, BandBlend[band]);
                color.a = 1f;
                for (int segment = 0; segment <= DomeSegments; segment++) _colors[band * (DomeSegments + 1) + segment] = color;
            }
            _mesh.colors = _colors;
        }

        // A cloud is a row of squashed low-polygon lumps, tallest in the middle, with a flat
        // underside: the same chunky shapes the game's rocks and bushes are made of.
        private static void AddCloud(List<Vector3> vertices, List<Color> colors, List<int> triangles,
            float azimuthDegrees, float elevationDegrees, float widthDegrees)
        {
            Vector3 centre = OnSphere(azimuthDegrees * Math.PI / 180.0, elevationDegrees * Math.PI / 180.0) * CloudDistance;
            Vector3 along = new Vector3(centre.z, 0f, -centre.x).normalized;
            float width = CloudDistance * widthDegrees * (float)Math.PI / 180f;
            for (int lump = 0; lump < LumpOffset.Length; lump++)
            {
                float radius = width * LumpRadius[lump];
                Vector3 lumpCentre = centre + along * (width * LumpOffset[lump]);
                int first = vertices.Count;
                for (int ring = 0; ring <= CloudRings; ring++)
                {
                    // From the flat underside (elevation 0) to the top of the lump.
                    double elevation = ring * (Math.PI / 2.0) / CloudRings;
                    for (int segment = 0; segment <= CloudSegments; segment++)
                    {
                        Vector3 unit = OnSphere(segment * 2.0 * Math.PI / CloudSegments, elevation);
                        vertices.Add(lumpCentre + new Vector3(unit.x * radius, unit.y * radius * LumpHeightToWidth, unit.z * radius));
                        colors.Add(Color.Lerp(CloudBase, CloudTop, unit.y));
                    }
                }
                AddGrid(triangles, first, CloudRings + 1, CloudSegments + 1);
            }
        }

        private static void AddGrid(List<int> triangles, int first, int rows, int columns)
        {
            for (int row = 0; row < rows - 1; row++)
            {
                for (int column = 0; column < columns - 1; column++)
                {
                    int a = first + row * columns + column;
                    int b = a + columns;
                    triangles.Add(a); triangles.Add(b); triangles.Add(a + 1);
                    triangles.Add(a + 1); triangles.Add(b); triangles.Add(b + 1);
                }
            }
        }

        private static Vector3 OnSphere(double azimuth, double elevation)
        {
            double flat = Math.Cos(elevation);
            return new Vector3((float)(Math.Sin(azimuth) * flat), (float)Math.Sin(elevation), (float)(Math.Cos(azimuth) * flat));
        }
    }
}
