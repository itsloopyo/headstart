// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Takelings House Party is a MonoBleedingEdge game on URP: nothing here exists for net35.
#if !NET35
using System;
using System.Reflection;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime.Modules
{
    public sealed partial class TakelingsSplitScreen
    {
        private const BindingFlags Any = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static;
        // The game's Rewired actions (RewiredConsts.Action.Move_Horizontal and Move_Vertical).
        private static readonly object[] MoveAcrossAction = { 1 };
        private static readonly object[] MoveAlongAction = { 2 };
        // Rewired's mouse axes by index: 0 across, 1 up.
        private static readonly object[] MouseAcross = { 0 };
        private static readonly object[] MouseUp = { 1 };

        private FieldInfo _rulesCurrent;
        private PropertyInfo _rulesStatus;
        private FieldInfo _viewCamInstance;
        private PropertyInfo _partyTakelingPlayers;
        private PropertyInfo _playerIsBot;
        private PropertyInfo _playerClientId;
        private PropertyInfo _playerNum;
        private PropertyInfo _playerTakeling;
        private PropertyInfo _playerInput;
        private PropertyInfo _playerName;
        private PropertyInfo _playerControls;
        private PropertyInfo _netSingleton;
        private PropertyInfo _netLocalClientId;
        private FieldInfo _gameManager;
        private PropertyInfo _isPaused;
        private MethodInfo _getAxisRaw;
        private FieldInfo _playerControllers;
        private PropertyInfo _helperHasMouse;
        private PropertyInfo _helperMouse;
        private PropertyInfo _helperJoysticks;
        private MethodInfo _axisRaw;
        private MethodInfo _getTemplate;
        private object[] _gamepadTemplate;
        private PropertyInfo _rightStick;
        private PropertyInfo _stickHorizontal;
        private PropertyInfo _stickVertical;
        private PropertyInfo _axisValue;
        private Type _movementControlsType;
        private PropertyInfo _moveTakelingStatus;
        private MethodInfo _statusHasAnyFlag;
        private object[] _attachedOrHidden;
        private Type _playerControllerType;
        private FieldInfo _controllerInputId;
        private PropertyInfo _controllerInput;
        private PropertyInfo _controllerMovement;
        private PropertyInfo _controllerMoveControls;
        private PropertyInfo _controllerIsOwner;
        private PropertyInfo _moveControlsMovement;
        private MethodInfo _moveServerRpc;
        private Type _materialSwitcherType;
        private MethodInfo _toggleOnPre;
        private MethodInfo _toggleOnPost;
        private MethodInfo _instantiateUnder;
        private Type _cameraDataType;
        private PropertyInfo _cameraStack;
        private PropertyInfo _cameraRenderType;
        private object _renderTypeBase;
        private object _renderTypeOverlay;
        private PropertyInfo _cameraPostProcessing;
        private PropertyInfo _cameraAllowHdr;
        private PropertyInfo _canvasSortingOrder;
        private Type _rawImageType;
        private PropertyInfo _rawImageTexture;

        private void FindGameMembers()
        {
            Type rules = GameType("GameRules");
            _rulesCurrent = Field(rules, "CurrentGameRules");
            _rulesStatus = Property(rules, "RoundStatus");
            _viewCamInstance = Field(GameType("Takelings.TakelingViewCam"), "Instance");
            _partyTakelingPlayers = Property(GameType("Takelings.PartyManager"), "TakelingPlayers");
            Type player = GameType("TakelingPlayer");
            _playerIsBot = Property(player, "IsBot");
            _playerClientId = Property(player, "ClientID");
            _playerNum = Property(player, "playerNum");
            _playerTakeling = Property(player, "CurrentTakeling");
            _playerInput = Property(player, "PlayerInput");
            _playerName = Property(player, "TakelingName");
            _playerControls = Property(player, "playerControls");
            Type net = GameType("Unity.Netcode.NetworkManager");
            _netSingleton = Property(net, "Singleton");
            _netLocalClientId = Property(net, "LocalClientId");
            Type gm = GameType("T_GameManager");
            _gameManager = Field(gm, "GM");
            _isPaused = Property(gm, "IsPaused");
            Type rewired = _playerInput.PropertyType;
            _getAxisRaw = rewired.GetMethod("GetAxisRaw", new[] { typeof(int) }) ?? throw new MissingMethodException(rewired.Name, "GetAxisRaw(int)");
            _playerControllers = Field(rewired, "controllers");
            Type helper = _playerControllers.FieldType;
            _helperHasMouse = Property(helper, "hasMouse");
            _helperMouse = Property(helper, "Mouse");
            _helperJoysticks = Property(helper, "Joysticks");
            Type withAxes = GameType("Rewired.ControllerWithAxes");
            _axisRaw = withAxes.GetMethod("GetAxisRaw", new[] { typeof(int) }) ?? throw new MissingMethodException(withAxes.Name, "GetAxisRaw(int)");
            // The game binds no look input, so a pad's right stick is read off the pad itself,
            // through Rewired's gamepad template, as unity.goose.first_person reads it.
            Type[] listed = _helperJoysticks.PropertyType.GetGenericArguments();
            if (listed.Length != 1) throw new MissingMemberException("Rewired's Player.controllers.Joysticks is not a list of one type, it is a " + _helperJoysticks.PropertyType);
            _getTemplate = listed[0].GetMethod("GetTemplate", new[] { typeof(Type) }) ?? throw new MissingMethodException(listed[0].Name, "GetTemplate(Type)");
            Type gamepad = GameType("Rewired.IGamepadTemplate");
            _gamepadTemplate = new object[] { gamepad };
            _rightStick = Property(gamepad, "rightStick");
            _stickHorizontal = Property(_rightStick.PropertyType, "horizontal");
            _stickVertical = Property(_rightStick.PropertyType, "vertical");
            _axisValue = Property(_stickHorizontal.PropertyType, "value");
            _movementControlsType = GameType("MovementControls");
            _moveTakelingStatus = Property(GameType("Takelings.BaseMoveControls"), "TakelingStatus");
            Type flags = GameType("Takelings.StatusFlags");
            _statusHasAnyFlag = Method(_moveTakelingStatus.PropertyType, "HasAnyFlag");
            _attachedOrHidden = new[] { Enum.ToObject(flags, (int)Enum.Parse(flags, "Attached") | (int)Enum.Parse(flags, "Hidden")) };
            _playerControllerType = GameType("Takelings.TakelingsPlayerController");
            _controllerInputId = Field(_playerControllerType, "inputId");
            _controllerInput = Property(_playerControllerType, "input");
            _controllerMovement = Property(_playerControllerType, "Movement");
            _controllerMoveControls = Property(_playerControllerType, "TargetMoveControls");
            _controllerIsOwner = Property(_playerControllerType, "IsOwner");
            Type moveControls = _controllerMoveControls.PropertyType;
            _moveControlsMovement = Property(moveControls, "Movement");
            _moveServerRpc = moveControls.GetMethod("MoveServerRpc", Any, null, new[] { typeof(Vector3) }, null) ?? throw new MissingMethodException(moveControls.Name, "MoveServerRpc(Vector3)");
            _materialSwitcherType = GameType("CameraMaterialSwitcher");
            _toggleOnPre = Method(_materialSwitcherType, "ToggleOnPreObjects");
            _toggleOnPost = Method(_materialSwitcherType, "ToggleOnPostObjects");
            // Not in the stubs the host builds against.
            _instantiateUnder = typeof(UnityEngine.Object).GetMethod("Instantiate", BindingFlags.Public | BindingFlags.Static, null, new[] { typeof(UnityEngine.Object), typeof(Transform) }, null)
                ?? throw new MissingMethodException("Object", "Instantiate(Object, Transform)");
            _cameraDataType = GameType("UnityEngine.Rendering.Universal.UniversalAdditionalCameraData");
            _cameraStack = Property(_cameraDataType, "cameraStack");
            _cameraRenderType = Property(_cameraDataType, "renderType");
            _renderTypeBase = Enum.Parse(_cameraRenderType.PropertyType, "Base");
            _renderTypeOverlay = Enum.Parse(_cameraRenderType.PropertyType, "Overlay");
            _cameraPostProcessing = Property(_cameraDataType, "renderPostProcessing");
            _cameraAllowHdr = Property(typeof(Camera), "allowHDR");
            _canvasSortingOrder = Property(typeof(Canvas), "sortingOrder");
            _rawImageType = GameType("UnityEngine.UI.RawImage");
            _rawImageTexture = Property(_rawImageType, "texture");
        }

        private bool Paused()
        {
            object gm = _gameManager.GetValue(null);
            return !MemberPath.IsNull(gm) && (bool)_isPaused.GetValue(gm, null);
        }
    }
}
#endif
