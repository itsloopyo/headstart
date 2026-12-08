// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using System.Reflection.Emit;
using HarmonyLib;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime.Modules
{
    public sealed partial class GooseFirstPerson
    {
        private void PatchGame()
        {
            Patch(Method(_cameraManagerType, "LateUpdate"), prefix: nameof(BeforeStockCamera), postfix: nameof(AfterStockCamera));
            Patch(GameType("GooseNoTetherZone").GetMethod("ShouldLimit", BindingFlags.Public | BindingFlags.Static)
                  ?? throw new MissingMethodException("GooseNoTetherZone", "ShouldLimit"), prefix: nameof(NoTetherInSplitScreen));
            Patch(Method(GameType("CoopBondStrain"), "Update"), prefix: nameof(BeforeBondStrain), postfix: nameof(AfterBondStrain));
            Patch(Method(_propType, "Update"), transpiler: nameof(PropDistantFromEveryGoose));
            Patch(Property(GameType("Floaties"), "isNowDistant").GetGetMethod(true), postfix: nameof(FloatiesDistantFromEveryGoose));
            MethodInfo stickAim = Method(_gooseType, "GetStickAim");
            Patch(stickAim, transpiler: nameof(MoveKeysAdded));
            Patch(stickAim, transpiler: nameof(MouseButtonWalksAhead));
            Patch(Method(_moverType, "Update"), prefix: nameof(BeforeMover), finalizer: nameof(AfterMover));
            Patch(Method(_moverType, "FixedUpdate"), postfix: nameof(AfterMoverFixed));
            Patch(_shoo, postfix: nameof(AfterShoo));
            Patch(Method(_cameraButtonsType, "Update"), prefix: nameof(NoZoomInFirstPerson));
            Patch(Method(_playerControlDetailsType, "ShouldIDonate"), postfix: nameof(KeyboardPlayerNeedsNoPad));
            Patch(Method(GameType("ScreenWipe"), "LateUpdate"), prefix: nameof(WipeFromViewCentre));
            Patch(Method(GameType("MenuSpacer"), "GetScale"), prefix: nameof(BeforeMenuScale), postfix: nameof(AfterMenuScale));
        }

        private void Patch(MethodBase target, string prefix = null, string postfix = null, string transpiler = null, string finalizer = null)
        {
            HarmonyMethod Of(string n) => n == null ? null : new HarmonyMethod(typeof(GooseFirstPerson).GetMethod(n, BindingFlags.NonPublic | BindingFlags.Static));
            _harmony.Patch(target, prefix: Of(prefix), postfix: Of(postfix), transpiler: Of(transpiler), finalizer: Of(finalizer));
        }

        // The game bends a goose back toward the other once they are far apart, so one camera
        // can hold both. With a view each there is nothing to hold them to.
        private static bool NoTetherInSplitScreen(ref bool __result)
        {
            if (_self == null || !_self.Split) return true;
            __result = false;
            return false;
        }

        // The strain marker between two geese at the end of the tether.
        private static void BeforeBondStrain(ref float ___distanceModifier, out float __state)
        {
            __state = ___distanceModifier;
            if (_self != null && _self.Split) ___distanceModifier = NoStrainDistance;
        }

        private static void AfterBondStrain(ref float ___distanceModifier, float __state) => ___distanceModifier = __state;

        // A prop is live only near the game's camera centre, which follows one goose when the two
        // are far apart. A prop near either goose stays live.
        private static IEnumerable<CodeInstruction> PropDistantFromEveryGoose(IEnumerable<CodeInstruction> instructions)
        {
            bool found = false;
            foreach (CodeInstruction instruction in instructions)
            {
                if (instruction.opcode == OpCodes.Stfld && Equals(instruction.operand, _self._propIsDistant))
                {
                    yield return new CodeInstruction(OpCodes.Ldarg_0);
                    yield return new CodeInstruction(OpCodes.Ldfld, _self._propCachedPosition);
                    yield return new CodeInstruction(OpCodes.Call, AccessTools.Method(typeof(GooseFirstPerson), nameof(DistantFromEveryGoose)));
                    found = true;
                }
                yield return instruction;
            }
            if (!found) throw new MissingFieldException("Prop.Update no longer sets isDistant");
        }

        private static void FloatiesDistantFromEveryGoose(MonoBehaviour __instance, ref bool __result) =>
            __result = DistantFromEveryGoose(__result, __instance.transform.position);

        private static bool DistantFromEveryGoose(bool distantFromCamera, Vector3 position) =>
            distantFromCamera && !(_self != null && _self.Split && _self.IsNearAGoose(position, PropDistance));

        // The game moves the goose with the arrow keys and has A and S on its camera zoom. A
        // first-person view is walked with W, A, S and D as well.
        private static IEnumerable<CodeInstruction> MoveKeysAdded(IEnumerable<CodeInstruction> instructions)
        {
            int found = 0;
            CodeInstruction previous = null;
            foreach (CodeInstruction instruction in instructions)
            {
                yield return instruction;
                if (instruction.Calls(_self._playerGetAxis))
                {
                    if (previous == null || (previous.opcode != OpCodes.Ldc_I4_2 && previous.opcode != OpCodes.Ldc_I4_3))
                        throw new InvalidOperationException("Goose.GetStickAim reads an axis other than its two movement axes");
                    yield return new CodeInstruction(OpCodes.Ldarg_0);
                    yield return new CodeInstruction(OpCodes.Ldc_I4, previous.opcode == OpCodes.Ldc_I4_2 ? MoveAcross : MoveAlong);
                    yield return new CodeInstruction(OpCodes.Call, AccessTools.Method(typeof(GooseFirstPerson), nameof(WithMoveKeys)));
                    found++;
                }
                previous = instruction;
            }
            if (found != 2) throw new MissingMethodException("Goose.GetStickAim no longer reads its two movement axes, it reads " + found);
        }

        private static float WithMoveKeys(float axis, MonoBehaviour goose, int action)
        {
            GooseFirstPerson self = _self;
            if (self == null || self.ViewOf(goose) == null || !self.Gameplay() ||
                !self.HasKeyboard(self._goosePlayer.GetValue(goose)))
                return axis;
            float keys = action == MoveAcross
                ? Held(KeyCode.D) - Held(KeyCode.A)
                : Held(KeyCode.W) - Held(KeyCode.S);
            return Mathf.Clamp(axis + keys, -1f, 1f);
        }

        private static float Held(KeyCode key) => Input.GetKey(key) ? 1f : 0f;

        // The game builds the stick's direction from the two axes or, while the mouse-move button is
        // held, from where the pointer is on screen. In first person the mouse turns the view and the
        // pointer is locked to its middle, so that button walks straight ahead.
        private static IEnumerable<CodeInstruction> MouseButtonWalksAhead(IEnumerable<CodeInstruction> instructions)
        {
            ConstructorInfo vector = AccessTools.Constructor(typeof(Vector3), new[] { typeof(float), typeof(float), typeof(float) });
            bool found = false;
            foreach (CodeInstruction instruction in instructions)
            {
                if (!found && instruction.opcode == OpCodes.Call && Equals(instruction.operand, vector))
                {
                    yield return new CodeInstruction(OpCodes.Ldarg_0);
                    instruction.operand = AccessTools.Method(typeof(GooseFirstPerson), nameof(Stick));
                    found = true;
                }
                yield return instruction;
            }
            if (!found) throw new MissingMethodException("Goose.GetStickAim no longer builds the stick's direction in place");
        }

        private static void Stick(out Vector3 stick, float across, float up, float along, MonoBehaviour goose)
        {
            GooseFirstPerson self = _self;
            if (self != null && self.ViewOf(goose) != null && self.MouseButtonHeld(goose))
            {
                across = 0f;
                along = 1f;
            }
            stick = new Vector3(across, up, along);
        }

        // The game speeds the goose up only as far as it already faces the stick, and turns it to
        // the stick meanwhile. A goose held on the view faces the view, so for the game's own speed
        // code the stick points along the goose, shortened by how far off straight ahead the real
        // push is; the real stick is put back after, for everything else that reads it. The same
        // method hands the stick to GooseEvents.CheckBadCorner, which so sees a goose that always
        // faces its stick: its bad corner event (CorneringSwitchTrigger) does not come in first
        // person, where the goose changes its way without turning.
        private static void BeforeMover(object __instance, out bool __state)
        {
            __state = false;
            GooseFirstPerson self = _self;
            if (self == null) return;
            var goose = (MonoBehaviour)self._moverGoose.GetValue(__instance);
            PlayerView p = self.ViewOf(goose);
            if (p == null) return;
            // The game holds a dragging goose facing what it pulls and moves it any way the stick
            // points (Dragger.FixedUpdate), so there the stick stays as it is.
            if ((bool)self._draggerActive.GetValue(self._gooseDragger.GetValue(goose)))
            {
                p.Way = Ahead(goose);
                return;
            }
            var stick = (Vector3)self._gooseStickAim.GetValue(goose);
            p.Stick = stick;
            float size = stick.magnitude;
            float along = 1f;
            if (size > NoStick)
            {
                p.Way = stick / size;
                along = Vector3.Dot(p.Way, Quaternion.Euler(0f, p.Yaw, 0f) * Vector3.forward);
            }
            self._gooseStickAim.SetValue(goose, goose.transform.forward * (size * GooseControls.SpeedShare(along)));
            __state = true;
        }

        // A finalizer, so the real stick goes back when Mover.Update throws as well.
        private static void AfterMover(object __instance, bool __state)
        {
            if (!__state) return;
            GooseFirstPerson self = _self;
            if (self == null) return;
            var goose = (MonoBehaviour)self._moverGoose.GetValue(__instance);
            PlayerView p = self.ViewOf(goose);
            if (p != null) self._gooseStickAim.SetValue(goose, p.Stick);
        }

        // A shoo turns the goose away from who shooed it and sets its speed (GooseShooer.Shoo),
        // and the game then carries it along its forward. In first person the body goes back to
        // the view, so the way it was sent is kept as the way it travels until the stick is pushed.
        private static void AfterShoo(MonoBehaviour ___goose, Vector3 direction)
        {
            GooseFirstPerson self = _self;
            PlayerView p = self?.ViewOf(___goose);
            if (p == null) return;
            direction.y = 0f;
            if (direction.sqrMagnitude > NoStick * NoStick) p.Way = direction.normalized;
        }

        private static Vector3 Ahead(MonoBehaviour goose) => Quaternion.Euler(0f, goose.transform.eulerAngles.y, 0f) * Vector3.forward;

        // The game has just walked the goose along its own forward and turned it toward the stick
        // (Mover.FixedUpdate, which does not run for a goose that drags or holds a pose). In first
        // person it travels the way the stick points in the view, and its body turns to the view.
        private static void AfterMoverFixed(object __instance, Rigidbody ___rb, float ___currentSpeed)
        {
            GooseFirstPerson self = _self;
            if (self == null) return;
            var goose = (MonoBehaviour)self._moverGoose.GetValue(__instance);
            PlayerView p = self.ViewOf(goose);
            if (p == null) return;
            Vector3 velocity = p.Way * ___currentSpeed;
            velocity.y = ___rb.velocity.y;
            ___rb.velocity = velocity;
            self._rigidbodyRotation.SetValue(___rb, Quaternion.Euler(0f, GooseControls.BodyYaw(goose.transform.eulerAngles.y, p.Yaw, Time.deltaTime), 0f), null);
        }

        // The zoom buttons move the game's far camera in and out, which a first-person view does
        // not draw from, and zoomed out the game stops showing where a hidden thing is.
        private static bool NoZoomInFirstPerson(object __instance)
        {
            GooseFirstPerson self = _self;
            if (self == null || !self.AnyActive) return true;
            self._zoomPreference.SetValue(__instance, self._zoomDefault);
            self._zoomBaseFromToggle.SetValue(__instance, self._zoomDefault);
            self._zoomBlocksXray.SetValue(__instance, false);
            return false;
        }

        // With two players the game hands a controller that reaches player one on to player two
        // whenever player two has none. With player two on the keyboard that takes player one's
        // pad as soon as it reconnects.
        private static void KeyboardPlayerNeedsNoPad(object other, ref bool __result)
        {
            GooseFirstPerson self = _self;
            if (!__result || self == null || !self.Split || !self.HasKeyboard(self._controlsPlayer.GetValue(other))) return;
            __result = false;
            Log.Line("goose: a controller reached player 1 and stays there: player 2 is on the keyboard");
        }

        // The game closes its circle wipe on the goose's head as its camera sees it; the
        // first-person camera is inside that head.
        private static void WipeFromViewCentre(ref Transform ___target, ref bool ___targetIsInGameWorld, ref bool ___targetRefreshRequested)
        {
            if (_self == null || !_self.AnyActive) return;
            ___target = null;
            ___targetIsInGameWorld = false;
            ___targetRefreshRequested = false;
        }

        // Menus are laid out from the game camera's aspect, half the screen's while split.
        private static void BeforeMenuScale(out Rect __state)
        {
            __state = default(Rect);
            if (_self == null || !_self.Split) return;
            __state = _self._camera.rect;
            _self._camera.rect = WholeScreen;
        }

        private static void AfterMenuScale(Rect __state)
        {
            if (_self != null && _self.Split) _self._camera.rect = __state;
        }
    }
}
