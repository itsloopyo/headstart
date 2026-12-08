// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using CameraUnlock.Core.Data;
using CameraUnlock.Core.Protocol;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// A receiver whose data counts as fresh for the player's DataFreshnessMs. HeadTrackingSession
    /// asks with the receiver's built-in age, so the session is handed this in its place.
    /// </summary>
    public sealed class FreshFor : ITrackingDataSource
    {
        private readonly ITrackingDataSource _inner;

        public FreshFor(ITrackingDataSource inner)
        {
            _inner = inner;
        }

        public int Ms;

        public bool IsReceiving => _inner.IsReceiving;
        public bool IsRemoteConnection => _inner.IsRemoteConnection;
        public bool IsFailed => _inner.IsFailed;
        public bool IsDataFresh(int maxAgeMs) => _inner.IsDataFresh(Ms);
        public TrackingPose GetLatestPose() => _inner.GetLatestPose();
        public PositionData GetLatestPosition() => _inner.GetLatestPosition();
        public void GetRawRotation(out float yaw, out float pitch, out float roll) => _inner.GetRawRotation(out yaw, out pitch, out roll);
        public bool TryConsumeRecenterRequest() => _inner.TryConsumeRecenterRequest();
        public void Recenter() => _inner.Recenter();
    }
}
