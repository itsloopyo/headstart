// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections;
using System.Collections.Generic;
using System.Reflection;
using CameraUnlock.Core.Unity.Effects;
using UniversalHeadTracking.Unity.Pose;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime.Modules
{
    /// <summary>
    /// The character's head turns as the player's does, for the player and for every other
    /// Headstart player in the same Photon (PUN 2) room. A game whose only synced look is the aim
    /// (PEAK's CharacterSyncData.lookValues turns the whole body and what it holds) has nothing
    /// that carries a head turn alone, so the turn goes over a Photon event of its own: each
    /// Headstart sends its head's turn, and turns the head of the character whose owner sent one.
    /// A client without Headstart ignores the event (PEAK's CustomCommandListener drops a code it
    /// has no package for). The turn goes over relative to where the sender looks, and is put on
    /// relative to where that character looks here, so a pitch or roll tips the head the same
    /// way on every screen whatever the body is doing. The heads are turned only for the
    /// frame's render, from the frame tick to the end of the frame, so game code never reads a
    /// turned head. A head that is a ragdoll's Rigidbody has its transform set twice a frame by
    /// this, back to where it was, which the next physics step takes as its pose.
    /// </summary>
    [Module("unity.photon.heads")]
    public sealed class PhotonHeads : Module
    {
        private const BindingFlags Static = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static;
        private const BindingFlags Instance = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance;
        // Further behind than this a sender is taken to have stopped, and its character's head
        // eases back to the game's.
        private const float StaleSeconds = 1f;
        // How fast a received turn is followed between the sender's updates.
        private const float FollowSeconds = 0.08f;
        private const float BindRetrySeconds = 2f;
        // A turn is sent as a unit quaternion; a payload this far from one is not a turn.
        private const float MinTurnLength = 0.5f;
        private const float MaxTurnLength = 1.5f;
        private const float NoDirectionSqr = 1e-6f;

        private MemberPath _characters;
        private MemberPath _actor;
        private MemberPath _head;
        private MemberPath _local;
        private MemberPath _look;
        private byte _code;
        private float _interval;
        private float _multiplier;

        private PropertyInfo _inRoom;
        private PropertyInfo _others;
        private MethodInfo _raise;
        private object _raiseOptions;
        private object _sendOptions;
        private object _client;
        private EventInfo _received;
        private Delegate _onEvent;
        private FieldInfo _eventCode;
        private PropertyInfo _eventSender;
        private PropertyInfo _eventData;
        private bool _bound;
        private float _nextBind;

        private sealed class Remote
        {
            public Quaternion Target = Quaternion.identity;
            public Quaternion Shown = Quaternion.identity;
            public float At;
        }

        private readonly Dictionary<int, Remote> _remotes = new Dictionary<int, Remote>();
        private readonly List<KeyValuePair<Transform, Quaternion>> _turned = new List<KeyValuePair<Transform, Quaternion>>();
        private readonly ItemRoots _itemRoots = new ItemRoots();
        // The head's turn in the world, for the player's own character.
        private Quaternion _ownTurn = Quaternion.identity;
        // The same turn relative to where the player looks, for the others.
        private Quaternion _sentTurnLocal = Quaternion.identity;
        private bool _sentTurn;
        private bool _sendingLogged;
        private float _nextSend;
        private bool _loggedCharacters;
        // Actors whose character's head has been logged as turned, or its head or look as
        // unreadable (the player's own is 0).
        private readonly HashSet<int> _loggedTurned = new HashSet<int>();
        private readonly HashSet<int> _loggedHead = new HashSet<int>();
        private readonly HashSet<int> _loggedLook = new HashSet<int>();
        private readonly float[] _payload = new float[4];

        private sealed class ItemRoots : IPathRoots
        {
            public IPathRoots Outer;
            public object Item;

            public bool TryGetRoot(string name, out object value)
            {
                if (name == "item")
                {
                    value = Item;
                    return Item != null;
                }
                return Outer.TryGetRoot(name, out value);
            }
        }

        public override void Start()
        {
            TomlTable t = Context.Settings;
            Profile.Reader r = Context.Reader;
            r.OnlyKeys(t, "[[module]] unity.photon.heads", "name", "characters", "actor", "head", "local", "look", "event_code", "rate_hz", "multiplier");
            _characters = r.Path(t, "characters");
            _actor = r.Path(t, "actor");
            _head = r.Path(t, "head");
            _local = r.Path(t, "local");
            _look = r.Path(t, "look");
            if (_characters == null || _actor == null || _head == null || _local == null || _look == null)
                r.Fail("characters, actor, head, look and local are all needed: the list of player characters, and on each ($item) its owner's Photon actor number, its head and the direction it looks in the world; local is the player's own character");
            double code = r.Number(t, "event_code", 0);
            // Photon keeps 200 and up for itself; PEAK drops codes under 6 it has no package for with an error.
            if (code < 6 || code > 199 || code != Math.Floor(code)) r.Fail("event_code must be a whole number from 6 to 199, one the game does not send");
            _code = (byte)code;
            double rate = r.Number(t, "rate_hz", 15);
            if (!(rate > 0 && rate <= 30)) r.Fail("rate_hz must be above 0 and at most 30");
            _interval = (float)(1.0 / rate);
            _multiplier = (float)r.Number(t, "multiplier", 1);
            if (!(_multiplier > 0)) r.Fail("multiplier must be above 0");
            _itemRoots.Outer = Context.Roots;
        }

        // PUN 2, read by name: the host is not built against it.
        private bool Bind()
        {
            if (_bound) return true;
            if (Time.unscaledTime < _nextBind) return false;
            _nextBind = Time.unscaledTime + BindRetrySeconds;
            Type network = Context.Types.Find("Photon.Pun.PhotonNetwork");
            if (network == null) throw new InvalidOperationException("[[module]] unity.photon.heads: the game has no Photon.Pun.PhotonNetwork");
            _client = StaticGet(network, "NetworkingClient");
            if (_client == null) return false;
            _inRoom = Need(network.GetProperty("InRoom", Static), "PhotonNetwork.InRoom");
            _others = Need(network.GetProperty("PlayerListOthers", Static), "PhotonNetwork.PlayerListOthers");
            Type raiseOptions = Need(Context.Types.Find("Photon.Realtime.RaiseEventOptions"), "Photon.Realtime.RaiseEventOptions");
            Type sendOptions = Need(Context.Types.Find("ExitGames.Client.Photon.SendOptions"), "ExitGames.Client.Photon.SendOptions");
            _raise = Need(network.GetMethod("RaiseEvent", Static, null, new[] { typeof(byte), typeof(object), raiseOptions, sendOptions }, null), "PhotonNetwork.RaiseEvent(byte, object, RaiseEventOptions, SendOptions)");
            // Others is RaiseEventOptions' default receiver group.
            _raiseOptions = Activator.CreateInstance(raiseOptions);
            _sendOptions = Need(sendOptions.GetField("SendUnreliable", Static), "SendOptions.SendUnreliable").GetValue(null);
            _received = Need(_client.GetType().GetEvent("EventReceived", Instance), "LoadBalancingClient.EventReceived");
            Type eventData = _received.EventHandlerType.GetGenericArguments()[0];
            _eventCode = Need(eventData.GetField("Code", Instance), "EventData.Code");
            _eventSender = Need(eventData.GetProperty("Sender", Instance), "EventData.Sender");
            _eventData = Need(eventData.GetProperty("CustomData", Instance), "EventData.CustomData");
            _onEvent = Delegate.CreateDelegate(_received.EventHandlerType, this, typeof(PhotonHeads).GetMethod(nameof(OnEvent), Instance));
            _received.AddEventHandler(_client, _onEvent);
            _bound = true;
            Log.Line("heads: listening for other Headstart players' head turns on Photon event " + _code);
            return true;
        }

        private static object StaticGet(Type t, string name)
        {
            PropertyInfo p = t.GetProperty(name, Static);
            if (p != null) return p.GetValue(null, null);
            FieldInfo f = t.GetField(name, Static);
            if (f != null) return f.GetValue(null);
            throw new MissingMemberException(t.FullName, name);
        }

        private static T Need<T>(T found, string what) where T : class =>
            found ?? throw new MissingMemberException("[[module]] unity.photon.heads: the game's Photon has no " + what);

        private void OnEvent(object data)
        {
            // The payload first: reading the code boxes it, for every event in the room.
            if (!(_eventData.GetValue(data, null) is float[] q) || q.Length != 4) return;
            if ((byte)_eventCode.GetValue(data) != _code) return;
            int sender = (int)_eventSender.GetValue(data, null);
            if (!_remotes.TryGetValue(sender, out Remote remote))
            {
                remote = new Remote();
                _remotes[sender] = remote;
                Log.Line("heads: actor " + sender + " sends its head's turn");
            }
            var turn = new Quaternion(q[0], q[1], q[2], q[3]);
            float n = Mathf.Sqrt(turn.x * turn.x + turn.y * turn.y + turn.z * turn.z + turn.w * turn.w);
            if (!(n > MinTurnLength && n < MaxTurnLength)) return;
            remote.Target = new Quaternion(turn.x / n, turn.y / n, turn.z / n, turn.w / n);
            remote.At = Time.unscaledTime;
        }

        public override void LateUpdate(bool applying, HeadPose head)
        {
            if (applying)
            {
                _ownTurn = HeadFollowLight.Scale(Context.Rig.DeltaRotation, _multiplier);
                Context.Rig.Clean(out Vector3 _, out Quaternion clean);
                _sentTurnLocal = Quaternion.Inverse(clean) * _ownTurn * clean;
            }
            else
            {
                _ownTurn = Quaternion.identity;
                _sentTurnLocal = Quaternion.identity;
            }
            if (!Bind()) return;
            Send(applying);
            float step = 1f - Mathf.Exp(-Time.unscaledDeltaTime / FollowSeconds);
            foreach (Remote remote in _remotes.Values)
            {
                Quaternion target = Time.unscaledTime - remote.At > StaleSeconds ? Quaternion.identity : remote.Target;
                remote.Shown = Quaternion.Slerp(remote.Shown, target, step);
            }
        }

        private void Send(bool applying)
        {
            // A head back at rest is sent once, so the others' copies come back with it.
            if (!applying && !_sentTurn) return;
            if (Time.unscaledTime < _nextSend) return;
            _nextSend = Time.unscaledTime + _interval;
            // PlayerListOthers builds a new array each read, so it is read at the send rate only.
            if (!(bool)_inRoom.GetValue(null, null) || ((Array)_others.GetValue(null, null)).Length == 0) return;
            Quaternion q = _sentTurnLocal;
            _payload[0] = q.x;
            _payload[1] = q.y;
            _payload[2] = q.z;
            _payload[3] = q.w;
            _raise.Invoke(null, new[] { _code, (object)_payload, _raiseOptions, _sendOptions });
            _sentTurn = applying;
            if (_sendingLogged) return;
            _sendingLogged = true;
            Log.Line("heads: the head's turn went to the other players in the Photon room on event " + _code);
        }

        // For the frame's render: the player's own character by the head pose, the others' by
        // what their Headstart sent, whether or not this player's own pose is on.
        public override void BeforeRender()
        {
            // A frame whose AfterRender did not run leaves its turns on; they come off before
            // the next go on, so turns never stack.
            PutHeadsBack();
            PathValue local = _local.Evaluate(Context.Roots, Context.Types);
            object own = local.Ok ? local.Value : null;
            if (own != null && !MemberPath.IsNull(own)) Turn(own, _ownTurn, 0, false);
            if (_remotes.Count == 0) return;
            PathValue list = _characters.Evaluate(Context.Roots, Context.Types);
            if (!list.Ok || !(list.Value is IEnumerable characters))
            {
                if (!_loggedCharacters) Log.Line("heads: " + _characters + " unreadable: " + (list.Ok ? "not a list" : list.Detail));
                _loggedCharacters = true;
                return;
            }
            foreach (object character in characters)
            {
                if (character == null || ReferenceEquals(character, own) || MemberPath.IsNull(character)) continue;
                _itemRoots.Item = character;
                PathValue actor = _actor.Evaluate(_itemRoots, Context.Types);
                if (!actor.Ok) continue;
                int sender = Convert.ToInt32(actor.Value);
                if (!_remotes.TryGetValue(sender, out Remote remote)) continue;
                Turn(character, remote.Shown, sender, true);
            }
            _itemRoots.Item = null;
        }

        // `relative`: the turn is relative to where the character looks, as the sender sent it.
        private void Turn(object character, Quaternion turn, int actor, bool relative)
        {
            if (turn == Quaternion.identity) return;
            _itemRoots.Item = character;
            PathValue v = _head.Evaluate(_itemRoots, Context.Types);
            Transform head = v.Ok ? Gates.TransformOf(v.Value) : null;
            if (head == null)
            {
                if (_loggedHead.Add(actor)) Log.Line("heads: " + Whose(actor) + " character's head " + _head + " unreadable: " + (v.Ok ? "not a Transform, Component or GameObject" : v.Detail));
                return;
            }
            if (relative)
            {
                PathValue look = _look.Evaluate(_itemRoots, Context.Types);
                if (!look.Ok || !(look.Value is Vector3 dir) || dir.sqrMagnitude < NoDirectionSqr)
                {
                    if (_loggedLook.Add(actor)) Log.Line("heads: " + Whose(actor) + " character's look " + _look + " unreadable: " + (look.Ok ? "not a direction" : look.Detail));
                    return;
                }
                Quaternion frame = Quaternion.LookRotation(dir, Vector3.up);
                turn = frame * turn * Quaternion.Inverse(frame);
            }
            _turned.Add(new KeyValuePair<Transform, Quaternion>(head, head.localRotation));
            head.rotation = turn * head.rotation;
            if (_loggedTurned.Add(actor)) Log.Line("heads: " + Whose(actor) + " character's head " + head.name + " turned with that player's head");
        }

        private static string Whose(int actor) => actor == 0 ? "the player's own" : "actor " + actor + "'s";

        public override void AfterRender() => PutHeadsBack();

        private void PutHeadsBack()
        {
            for (int i = _turned.Count - 1; i >= 0; i--)
            {
                KeyValuePair<Transform, Quaternion> kv = _turned[i];
                if (!MemberPath.IsNull(kv.Key)) kv.Key.localRotation = kv.Value;
            }
            _turned.Clear();
        }

        public override void Dispose()
        {
            PutHeadsBack();
            if (_bound) _received.RemoveEventHandler(_client, _onEvent);
            _bound = false;
        }
    }
}
