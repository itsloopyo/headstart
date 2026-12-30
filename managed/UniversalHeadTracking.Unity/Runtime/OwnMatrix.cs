// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// A matrix that Unity works out for a camera until something sets it, as its view matrix is from its transform.
    /// Once set it stays as it is while the camera moves on, and Unity does not say which of the two it is.
    /// </summary>
    internal sealed class OwnMatrix<TCamera, TMatrix>
    {
        public struct Kept
        {
            internal bool Set;
            internal TMatrix Value;
        }

        private readonly Func<TCamera, TMatrix> _get;
        private readonly Action<TCamera, TMatrix> _set;
        private readonly Action<TCamera> _reset;
        private readonly Func<TMatrix, TMatrix, bool> _same;

        public OwnMatrix(Func<TCamera, TMatrix> get, Action<TCamera, TMatrix> set, Action<TCamera> reset, Func<TMatrix, TMatrix, bool> same)
        {
            _get = get;
            _set = set;
            _reset = reset;
            _same = same;
        }

        /// <summary>
        /// Before the camera is moved. Whether the matrix is set can only be told here: a rotation that is read and
        /// written back is rounded, and the matrix worked out from it is then another one.
        /// </summary>
        public Kept Read(TCamera camera)
        {
            var kept = new Kept { Value = _get(camera) };
            _reset(camera);
            kept.Set = !_same(_get(camera), kept.Value);
            if (kept.Set) _set(camera, kept.Value);
            return kept;
        }

        /// <summary>Once the camera is back where it was.</summary>
        public void PutBack(TCamera camera, Kept kept)
        {
            _reset(camera);
            if (kept.Set) _set(camera, kept.Value);
        }
    }
}
