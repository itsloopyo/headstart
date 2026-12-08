// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using System.Reflection.Emit;
using HarmonyLib;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// [first_person.controls]: player one's first person played like a shooter. The controls hold while
    /// first person is on, nothing holds it, and the body carries an enabled component of exactly the
    /// control type (a body run by a subclass, such as the game's AI, keeps the game's controls). Then:
    /// <list type="bullet">
    /// <item>The view's yaw is its own, turned by the mouse with no easing (and by a stick axis at a
    /// set rate), and the eye faces it, level. It starts from the body's facing when the controls
    /// take over a new body or after more than half a second off. The head pose goes on top of it
    /// and never feeds it.</item>
    /// <item>With a pitch axis the eye also looks up and down by a pitch of its own, turned the same
    /// way and stopped short of straight up and down. It starts level whenever the yaw starts from
    /// the body. The offset to the eyes and the camera the game moves by stay level.</item>
    /// <item>The control turns its move input into a world direction by a camera transform it keeps.
    /// Its method reads that field through <see cref="CameraOf"/>, which hands player one's control
    /// a transform facing the view's yaw, so forward is forward in the view and the game moves the
    /// character by its own code. Every other instance (the other players, the AI) reads its own.</item>
    /// <item>With move, the W, A, S and D keys move the character along the view at a full push when
    /// the game's own input moved it nowhere that frame.</item>
    /// <item>The cursor is locked and hidden while the controls hold and the game has focus. It is let
    /// go as soon as the game shows it, so the cursor gate can see a menu.</item>
    /// </list>
    /// </summary>
    public sealed class FirstPersonControls
    {
        private const string HarmonyId = "headstart.unity.first_person_controls";
        private const string Where = "[first_person.controls] ";
        private const BindingFlags Declared = BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly;

        private static FirstPersonControls _instance;
        private static FieldInfo _cameraField;
        private static readonly MethodInfo CameraOfMethod = typeof(FirstPersonControls).GetMethod(nameof(CameraOf), BindingFlags.NonPublic | BindingFlags.Static);
        // Not in the stubs; Nippon Marathon's Unity 2017.4 has it (its UnityEngine.CoreModule.xml).
        private static readonly PropertyInfo IsFocused = typeof(Application).GetProperty("isFocused", BindingFlags.Public | BindingFlags.Static);
        // A short hold (a camera settling) keeps the view's yaw; a longer one starts it from the body.
        private const float KeepYawS = 0.5f;
        // Short of straight up and down: CameraRig.LeanBasis reads the view's yaw back out of its
        // rotation, which has none there.
        private const float PitchLimitDeg = 85f;

        private const float PatchRetryS = 1f;
        private const float ControlScanS = 1f;
        private const float MinMoveSqr = 1e-6f;
        private readonly FirstPersonControlsSection _section;
        private readonly TypeIndex _types;
        private readonly CameraRig _rig;
        private readonly Harmony _harmony = new Harmony(HarmonyId);
        // Application.isFocused's getter, asked each frame: through PropertyInfo.GetValue it boxes.
        private readonly Func<bool> _focused;
        private bool _tried;
        private bool _patched;
        private bool _waitLogged;
        private float _nextTry;
        private Type _controlType;
        private FieldInfo[] _move;

        private int _turnFrame = -1;
        private bool _engaged;
        private Transform _body;
        private Behaviour _control;
        private Transform _foundBody;
        private Behaviour _found;
        private float _nextScan;
        private Transform _noControl;
        private float _releasedAt = float.NegativeInfinity;
        private bool _thrown;
        private bool _handed;
        private float _yaw;
        private float _pitch;
        private Transform _yawBody;
        private GameObject _proxy;

        // The push in the world, and how far off straight ahead in the view it was, as the control
        // method left the move on the frame _pushFrame.
        private int _pushFrame = -1;
        private Vector3 _push;
        private float _pushOffAheadDeg;

        private bool _cursorHeld;
        private bool _cursorYielded;
        private int _lockedFrame = -1;
        private int _lockWas;
        private bool _visibleWas;

        public FirstPersonControls(FirstPersonControlsSection section, TypeIndex types, CameraRig rig)
        {
            if (rig.FirstPerson.Facing != null)
                throw new InvalidOperationException("[first_person.controls] and a [[module]] that steers the view itself both say where the eye looks");
            if (IsFocused == null) throw new MissingMemberException("[first_person.controls] this Unity has no Application.isFocused, so the cursor cannot be held only while the game has focus");
            _focused = (Func<bool>)Delegate.CreateDelegate(typeof(Func<bool>), IsFocused.GetGetMethod());
            _section = section;
            _types = types;
            _rig = rig;
            _instance = this;
            rig.FirstPerson.Facing = Facing;
            if (section.MousePitchAxis != null || section.StickPitchAxis != null) rig.FirstPerson.PitchUpDeg = PitchUp;
        }

        /// <summary>Patches the game's control method once its types have loaded. Main thread, each frame.</summary>
        public void Update()
        {
            if (_tried || Engine.UnscaledTime < _nextTry) return;
            _nextTry = Engine.UnscaledTime + PatchRetryS;
            Type control = _types.Find(_section.ControlType);
            if (control == null)
            {
                if (!_waitLogged) Log.Line("first person: controls wait for " + _section.ControlType + " to load");
                _waitLogged = true;
                return;
            }
            // Tried once: a throw below names what the game does not have, and is not retried.
            _tried = true;
            Patch(control);
        }

        private void Patch(Type control)
        {
            if (!typeof(MonoBehaviour).IsAssignableFrom(control)) throw new InvalidOperationException(Where + "control " + control.FullName + " is not a MonoBehaviour");
            MethodInfo method = control.GetMethod(_section.Method, Declared, null, Type.EmptyTypes, null);
            if (method == null || method.IsAbstract) throw new InvalidOperationException(Where + control.FullName + " declares no " + _section.Method + "() with a body");
            FieldInfo camera = Field(control, _section.CameraField);
            if (camera == null || camera.FieldType != typeof(Transform))
                throw new InvalidOperationException(Where + "camera: " + control.FullName + " has no Transform field " + _section.CameraField);
            if (_section.Move != null) FindMoveFields(control);
            // Unity throws for an axis its input settings do not define: found now, not mid-race.
            Input.GetAxisRaw(_section.MouseAxis);
            if (_section.StickAxis != null) Input.GetAxis(_section.StickAxis);
            if (_section.MousePitchAxis != null) Input.GetAxisRaw(_section.MousePitchAxis);
            if (_section.StickPitchAxis != null) Input.GetAxis(_section.StickPitchAxis);

            _cameraField = camera;
            _harmony.Patch(method,
                transpiler: new HarmonyMethod(typeof(FirstPersonControls).GetMethod(nameof(ViewCamera), BindingFlags.NonPublic | BindingFlags.Static)),
                postfix: _move == null ? null : new HarmonyMethod(typeof(FirstPersonControls).GetMethod(nameof(AddKeys), BindingFlags.NonPublic | BindingFlags.Static)));
            _controlType = control;
            _patched = true;
            Log.Line("first person: patched " + control.FullName + "." + _section.Method + " to read " + _section.CameraField + " from the view for player one; " +
                     _section.MouseAxis + (_section.StickAxis != null ? " and " + _section.StickAxis : "") + " turn the view" +
                     (_section.MousePitchAxis != null ? ", " + _section.MousePitchAxis + " looks up and down" : "") +
                     (_section.StickPitchAxis != null ? ", " + _section.StickPitchAxis + " looks up and down" : "") +
                     (_move != null ? ", W A S D move along it" : ""));
        }

        private void FindMoveFields(Type control)
        {
            _move = new FieldInfo[_section.Move.Count];
            Type t = control;
            for (int i = 0; i < _move.Length; i++)
            {
                _move[i] = Field(t, _section.Move[i]);
                if (_move[i] == null) throw new InvalidOperationException(Where + "move: " + t.FullName + " has no field " + _section.Move[i]);
                t = _move[i].FieldType;
            }
            if (t != typeof(Vector3)) throw new InvalidOperationException(Where + "move: " + string.Join(".", _section.Move.ToArray()) + " is a " + t.Name + ", not a Vector3");
        }

        /// <summary>Each frame at the end of the host's LateUpdate: the cursor follows whether the controls hold.</summary>
        public void LateUpdate()
        {
            Refresh();
            HoldCursor(_engaged && _focused());
        }

        /// <summary>Whether the controls hold player one's character, as of the last LateUpdate.</summary>
        public bool Engaged => _engaged;

        /// <summary>
        /// With move: how many degrees off straight ahead in the view the character is pushed this
        /// frame, 0 to 180; negative while it is not pushed or the controls do not hold.
        /// </summary>
        public float PushOffAheadDeg => _engaged && _pushFrame == Time.frameCount ? _pushOffAheadDeg : -1f;

        /// <summary>
        /// With move: the push in the world as the control last held it, true while the controls hold
        /// and it was read this frame or the one before (an animator on the physics clock moves the
        /// character before the frame's Update reads the push).
        /// </summary>
        public bool TryPush(out Vector3 push)
        {
            push = _push;
            return _engaged && _pushOffAheadDeg >= 0 && Time.frameCount - _pushFrame <= 1;
        }

        /// <summary>Gives the cursor back; the host calls it when its LateUpdate throws, before rethrowing.</summary>
        public void ReleaseCursor() => HoldCursor(false);

        public void Dispose()
        {
            HoldCursor(false);
            _harmony.UnpatchAll(HarmonyId);
            if (_proxy != null) UnityEngine.Object.Destroy(_proxy);
            _rig.FirstPerson.Facing = null;
            _rig.FirstPerson.PitchUpDeg = null;
            if (_instance == this) _instance = null;
        }

        private Quaternion ViewFacing => Quaternion.Euler(0f, _yaw, 0f);

        // Asked by the eye once the host has settled this frame's gates and hotkey.
        private Quaternion Facing()
        {
            Turn();
            Refresh();
            if (_engaged) return ViewFacing;
            Transform body = _rig.FirstPerson.Body;
            return FirstPerson.Level(body.forward, body.up);
        }

        // Asked by the eye straight after Facing, which has turned the view for this frame.
        private float PitchUp() => _engaged ? _pitch : 0f;

        // Whether the controls hold, read afresh: in the game's Update FirstPersonHeld and On are still
        // last frame's, and the host's LateUpdate may change them.
        private void Refresh()
        {
            FirstPerson fp = _rig.FirstPerson;
            Transform body = _patched && fp.On && !_rig.FirstPersonHeld ? fp.Body : null;
            Behaviour control = body == null ? null : ControlOn(body);
            bool engaged = control != null && Engine.ActiveAndEnabled(control);
            if (engaged && (!_engaged || !ReferenceEquals(body, _body)))
            {
                if (!ReferenceEquals(body, _yawBody) || Engine.UnscaledTime - _releasedAt > KeepYawS)
                {
                    _yaw = FirstPerson.Level(body.forward, body.up).eulerAngles.y;
                    _pitch = 0f;
                }
                _yawBody = body;
                _handed = false;
            }
            if (_engaged && !engaged)
            {
                Log.Line("first person: the game's own controls");
                _releasedAt = Engine.UnscaledTime;
            }
            if (engaged) _noControl = null;
            else if (body != null && !ReferenceEquals(body, _noControl))
            {
                Log.Line("first person: " + body.name + " has no enabled " + _controlType.FullName + ", so the game's own controls stay");
                _noControl = body;
            }
            _engaged = engaged;
            _body = body;
            _control = engaged ? control : null;
        }

        // The mouse and stick turn the view once a frame, from whichever asks first.
        private void Turn()
        {
            if (_turnFrame == Time.frameCount) return;
            _turnFrame = Time.frameCount;
            Refresh();
            if (!_engaged) return;
            // The frame after a lock is skipped in case the warp to the centre reads as a mouse move.
            bool readMouse = Time.frameCount != _lockedFrame + 1 && _focused();
            float mouse = readMouse ? Input.GetAxisRaw(_section.MouseAxis) : 0f;
            float stick = _section.StickAxis != null ? Input.GetAxis(_section.StickAxis) : 0f;
            _yaw = FirstPersonTurn.Turn(_yaw, mouse, _section.DegreesPerUnit, stick, _section.StickDegreesPerSecond, Engine.UnscaledDeltaTime);
            float mouseUp = readMouse && _section.MousePitchAxis != null ? Input.GetAxisRaw(_section.MousePitchAxis) : 0f;
            float stickUp = _section.StickPitchAxis != null ? Input.GetAxis(_section.StickPitchAxis) : 0f;
            _pitch = FirstPersonTurn.Pitch(_pitch, mouseUp, _section.DegreesPerUnit, stickUp, _section.StickDegreesPerSecond, Engine.UnscaledDeltaTime, PitchLimitDeg);
        }

        // The body's own component of exactly the control type; a subclass is another controller.
        private Behaviour ControlOn(Transform body)
        {
            bool same = ReferenceEquals(body, _foundBody);
            if (same && (ReferenceEquals(_found, null) ? Engine.UnscaledTime < _nextScan : !MemberPath.IsNull(_found))) return _found;
            _foundBody = body;
            _found = null;
            _nextScan = Engine.UnscaledTime + ControlScanS;
            foreach (MonoBehaviour b in body.GetComponentsInChildren<MonoBehaviour>(true))
            {
                if (b != null && b.GetType() == _controlType)
                {
                    _found = b;
                    break;
                }
            }
            return _found;
        }

        private bool Drives(Component control)
        {
            if (control.GetType() != _controlType) return false;
            Turn();
            return _engaged && ReferenceEquals(control, _control);
        }

        // A throw here stops the game's control method for every runner it runs on, so the first one
        // goes to Headstart's log as well as the game's.
        private void Threw(Exception e)
        {
            if (!_thrown) Log.Line("first person: the controls threw in the game's control method (later throws go only to Player.log): " + e);
            _thrown = true;
        }

        private Transform Proxy()
        {
            if (MemberPath.IsNull(_proxy))
            {
                _proxy = new GameObject("Headstart first-person view") { hideFlags = HideFlags.HideAndDontSave };
                UnityEngine.Object.DontDestroyOnLoad(_proxy);
            }
            Transform t = _proxy.transform;
            t.position = _body.position;
            t.rotation = ViewFacing;
            if (!_handed)
            {
                Log.Line("first person: " + _body.name + " moves along the view, which the mouse turns");
                _handed = true;
            }
            return t;
        }

        // Replaces the method's every read of the camera field with CameraOf(this).
        private static IEnumerable<CodeInstruction> ViewCamera(IEnumerable<CodeInstruction> instructions)
        {
            int found = 0;
            var result = new List<CodeInstruction>();
            foreach (CodeInstruction i in instructions)
            {
                if (i.opcode == OpCodes.Ldfld && Equals(i.operand, _cameraField))
                {
                    i.opcode = OpCodes.Call;
                    i.operand = CameraOfMethod;
                    found++;
                }
                result.Add(i);
            }
            if (found == 0) throw new MissingFieldException("[first_person.controls] the control method never reads " + _cameraField.Name);
            return result;
        }

        private static Transform CameraOf(Component control)
        {
            FirstPersonControls self = _instance;
            if (self != null)
            {
                try
                {
                    if (self.Drives(control)) return self.Proxy();
                }
                catch (Exception e)
                {
                    self.Threw(e);
                    throw;
                }
            }
            return (Transform)_cameraField.GetValue(control);
        }

        private static void AddKeys(object __instance)
        {
            FirstPersonControls self = _instance;
            if (self == null) return;
            try
            {
                self.AddKeysTo((Component)__instance);
            }
            catch (Exception e)
            {
                self.Threw(e);
                throw;
            }
        }

        private void AddKeysTo(Component control)
        {
            if (!Drives(control)) return;
            Vector3 move = ReadMove(control);
            if (move.sqrMagnitude == 0f && FirstPersonTurn.Keys(Input.GetKey(KeyCode.W), Input.GetKey(KeyCode.S), Input.GetKey(KeyCode.A), Input.GetKey(KeyCode.D), out float across, out float along))
            {
                Vector3 up = control.transform.up;
                Vector3 keys = ViewFacing * new Vector3(across, 0f, along);
                keys -= up * Vector3.Dot(keys, up);
                if (keys.sqrMagnitude >= MinMoveSqr)
                {
                    move = keys.normalized;
                    WriteMove(control, 0, move);
                }
            }
            Vector3 inView = Quaternion.Inverse(ViewFacing) * move;
            _push = move;
            _pushFrame = Time.frameCount;
            _pushOffAheadDeg = inView.x * inView.x + inView.z * inView.z < MinMoveSqr ? -1f : FirstPersonTurn.OffAheadDeg(inView.x, inView.z);
        }

        private Vector3 ReadMove(object control)
        {
            object v = control;
            foreach (FieldInfo f in _move) v = f.GetValue(v);
            return (Vector3)v;
        }

        // A struct on the way is read as a boxed copy, written into, and put back.
        private void WriteMove(object owner, int i, Vector3 value)
        {
            FieldInfo f = _move[i];
            if (i == _move.Length - 1)
            {
                f.SetValue(owner, value);
                return;
            }
            object inner = f.GetValue(owner);
            WriteMove(inner, i + 1, value);
            if (f.FieldType.IsValueType) f.SetValue(owner, inner);
        }

        private void HoldCursor(bool hold)
        {
            // The game showing the cursor (a menu) wins: let go so the cursor gate can see it, and stay
            // let go until the controls stop holding or the game hides it again.
            if (_cursorHeld && Engine.CursorVisible) _cursorYielded = true;
            else if (_cursorYielded && (!hold || !Engine.CursorVisible)) _cursorYielded = false;
            if (_cursorYielded) hold = false;
            if (hold && !_cursorHeld)
            {
                _visibleWas = Engine.CursorVisible;
                _lockWas = Engine.LockCursor();
                Engine.CursorVisible = false;
                _cursorHeld = true;
                _lockedFrame = Time.frameCount;
            }
            else if (!hold && _cursorHeld)
            {
                // Each is put back only if it is still as we set it; the game may have set the other.
                if (Engine.CursorLocked) Engine.RestoreCursorLock(_lockWas);
                if (!Engine.CursorVisible) Engine.CursorVisible = _visibleWas;
                _cursorHeld = false;
            }
        }

        private static FieldInfo Field(Type type, string name)
        {
            for (Type t = type; t != null; t = t.BaseType)
            {
                FieldInfo f = t.GetField(name, Declared);
                if (f != null) return f;
            }
            return null;
        }
    }
}
