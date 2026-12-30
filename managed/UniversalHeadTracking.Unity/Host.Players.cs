// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections;
using UniversalHeadTracking.Unity.Profiles;
using UniversalHeadTracking.Unity.Runtime;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    public sealed partial class Host
    {
        // What AssignPlayers finds for each player this frame, kept between frames so it makes no arrays.
        private Camera[] _assignedCameras;
        private GameObject[] _assignedReticles;
        private object[] _assignedItems;

        // Each listed camera to the player its index path reads on it.
        private void AssignPlayers()
        {
            if (_assignedCameras == null)
            {
                _assignedCameras = new Camera[_players.Count];
                _assignedReticles = new GameObject[_players.Count];
                _assignedItems = new object[_players.Count];
            }
            Camera[] cameras = _assignedCameras;
            GameObject[] reticles = _assignedReticles;
            object[] assigned = _assignedItems;
            Array.Clear(cameras, 0, cameras.Length);
            Array.Clear(reticles, 0, reticles.Length);
            Array.Clear(assigned, 0, assigned.Length);
            PathValue list = _profile.Players.Cameras.Evaluate(this, _types);
            if (list.Ok && list.Value is IEnumerable items)
            {
                foreach (object item in items)
                {
                    if (MemberPath.IsNull(item)) continue;
                    _item = item;
                    try
                    {
                        AssignItem(item, cameras, reticles, assigned);
                    }
                    finally
                    {
                        _item = null;
                    }
                }
            }
            else if (!list.Ok && _logged.Add("players cameras|" + list.Detail))
            {
                Log.Line("players: cameras " + _profile.Players.Cameras + " unreadable: " + list.Detail);
            }
            for (int i = 0; i < _players.Count; i++)
            {
                Player p = _players[i];
                p.Rig.Track(cameras[i]);
                p.Item = assigned[i];
                p.Reticle = reticles[i];
                FirstPerson own = p.Rig.FirstPerson != null && p.Rig.FirstPerson.OnItem ? p.Rig.FirstPerson : null;
                if (assigned[i] == null)
                {
                    p.ItemBlocked = null;
                    p.ItemBlockedFirstPerson = null;
                    own?.Lost();
                    continue;
                }
                // The gates and the body on this player's item, read with $item set to it.
                _item = assigned[i];
                try
                {
                    bool marked = false;
                    p.ItemBlocked = _gates.BlockedOnItem(false, ref marked);
                    p.ItemBlockedFirstPerson = marked ? _gates.BlockedOnItem(true, ref marked) : p.ItemBlocked;
                    own?.ReadOnItem();
                }
                finally
                {
                    _item = null;
                }
            }
        }

        // Whether `item` is a player's, and that player's view is at the character's eye.
        private bool AtEyeOnItem(object item)
        {
            if (_assignedItems == null) return false;
            for (int i = 0; i < _assignedItems.Length; i++)
                if (ReferenceEquals(_assignedItems[i], item)) return _players[i].Rig.AtEye;
            return false;
        }

        // One listed item ($item, set by the caller) to the player its index reads. A null link on
        // the way (a screen with no player in its slot yet) is nothing to assign, said nowhere.
        private void AssignItem(object item, Camera[] cameras, GameObject[] reticles, object[] assigned)
        {
            PathValue index = _profile.Players.Index.Evaluate(this, _types);
            if (!index.Ok)
            {
                if (index.Status != PathStatus.Null && _logged.Add("players index|" + index.Detail))
                    Log.Line("players: index " + _profile.Players.Index + " unreadable: " + index.Detail);
                return;
            }
            int read = (int)Gates.Number(index.Value);
            int i = read - _profile.Players.First;
            if (i < 0 || i >= cameras.Length)
            {
                if (_logged.Add("players range|" + read)) Log.Line("players: a camera reads player index " + read + ", outside the " + cameras.Length + " players");
                return;
            }
            Camera cam = _profile.Players.Camera.Count == 0 ? CameraRig.CameraOf(item) : CameraOnItem();
            if (cameras[i] != null)
            {
                if (_logged.Add("players twice|" + read)) Log.Line("players: two items read player index " + read + "; the first with an enabled camera is that player's");
                if (Engine.ActiveAndEnabled(cameras[i]) || cam == null || !Engine.ActiveAndEnabled(cam)) return;
            }
            cameras[i] = cam;
            assigned[i] = item;
            if (_profile.Players.Reticle != null) reticles[i] = ReadOnItem(_profile.Players.Reticle, "reticle", v => Gates.TransformOf(v)?.gameObject);
        }

        // [players] camera on the item being assigned: the first that reads an enabled camera, else
        // the last one read (a disabled camera draws nothing, so its rig applies nothing).
        private Camera CameraOnItem()
        {
            Camera last = null;
            foreach (MemberPath path in _profile.Players.Camera)
            {
                Camera c = ReadOnItem(path, "camera", v => CameraRig.CameraOf(v));
                if (c == null) continue;
                if (Engine.ActiveAndEnabled(c)) return c;
                last = c;
            }
            return last;
        }

        // A [players] path read on the item being assigned ($item); null when it does not read, said once
        // unless a link on the way is null (an F1 cockpit camera on a car that has none).
        private T ReadOnItem<T>(MemberPath path, string what, Func<object, T> take) where T : class
        {
            PathValue v = path.Evaluate(this, _types);
            if (v.Ok) return take(v.Value);
            if (v.Status != PathStatus.Null && _logged.Add("players " + what + "|" + v.Detail)) Log.Line("players: " + what + " " + path + " unreadable: " + v.Detail);
            return null;
        }
    }
}
