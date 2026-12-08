// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections;
using System.Reflection;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime.Modules
{
    public sealed partial class GooseFirstPerson
    {
        // The game's ids for its two movement axes (RewiredConsts.Action.Move_X and Move_Y).
        private const int MoveAcross = 2;
        private const int MoveAlong = 3;
        // RewiredConsts.Action.MouseMove: held, the goose walks toward the pointer.
        private static readonly object[] MouseMove = { 35 };

        private Type _cameraManagerType;
        private FieldInfo _cameraManagerCamera;
        private FieldInfo _gameManagerGeese;
        private Type _gameManagerType;
        private Type _gooseType;
        private FieldInfo _gooseHead;
        private FieldInfo _gooseSteering;
        private FieldInfo _gooseStickAim;
        private FieldInfo _gooseUseMouseAim;
        private FieldInfo _gooseDragger;
        private FieldInfo _draggerActive;
        private FieldInfo _goosePlayer;
        private FieldInfo _playerControllers;
        private PropertyInfo _hasKeyboard;
        private PropertyInfo _hasMouse;
        private PropertyInfo _rigidbodyRotation;
        private MethodInfo _shoo;
        private PropertyInfo _joysticks;
        private MethodInfo _playerGetButton;
        private MethodInfo _getTemplate;
        private object[] _gamepadTemplate;
        private PropertyInfo _rightStick;
        private PropertyInfo _stickHorizontal;
        private PropertyInfo _axisValue;
        private FieldInfo _controlMode;
        private Type _postProcessingManagerType;
        private Type _depthOfFieldControllerType;
        private FieldInfo _depthOfFieldSettings;
        private FieldInfo _effectActive;
        private PropertyInfo _gameCollectionsInstance;
        private FieldInfo _allBrains;
        private FieldInfo _brainCullingLayer;
        private FieldInfo _brainImagines;
        private FieldInfo _imaginesCamera;
        private FieldInfo _imaginesObject;
        private FieldInfo _imaginesIdeal;
        private MethodInfo _imaginesReposition;
        private PropertyInfo _cullingManagerInstance;
        private MethodInfo _cullingManagerWake;
        private Type _moverType;
        private FieldInfo _moverGoose;
        private Type _cameraButtonsType;
        private FieldInfo _zoomPreference;
        private FieldInfo _zoomBaseFromToggle;
        private FieldInfo _zoomBlocksXray;
        private object _zoomDefault;
        private Type _playerControlDetailsType;
        private FieldInfo _controlsPlayer;
        private Type _propType;
        private FieldInfo _propIsDistant;
        private FieldInfo _propCachedPosition;
        private MethodInfo _playerGetAxis;

        private void FindGameMembers()
        {
            _cameraManagerType = GameType("CameraManager");
            _cameraManagerCamera = Field(_cameraManagerType, "myCamera");
            _gameManagerType = GameType("GameManager");
            _gameManagerGeese = Field(_gameManagerType, "allGeese");
            _gooseType = GameType("Goose");
            _gooseHead = Field(_gooseType, "head");
            _gooseSteering = Field(_gooseType, "cameraTransform");
            _gooseStickAim = Field(_gooseType, "stickAim");
            _gooseUseMouseAim = Field(_gooseType, "useMouseAim");
            _gooseDragger = Field(_gooseType, "dragger");
            _draggerActive = Field(_gooseDragger.FieldType, "active");
            Type shooer = GameType("GooseShooer");
            _shoo = shooer.GetMethod("Shoo", BindingFlags.Instance | BindingFlags.Public, null, new[] { typeof(Vector3), typeof(bool), typeof(bool) }, null)
                    ?? throw new MissingMethodException(shooer.Name, "Shoo(Vector3, bool, bool)");
            Field(shooer, "goose");
            _goosePlayer = Field(_gooseType, "player");
            Type rewiredPlayer = _goosePlayer.FieldType;
            _playerGetAxis = rewiredPlayer.GetMethod("GetAxis", new[] { typeof(int) }) ?? throw new MissingMethodException(rewiredPlayer.Name, "GetAxis(int)");
            _playerControllers = Field(rewiredPlayer, "controllers");
            _playerGetButton = rewiredPlayer.GetMethod("GetButton", new[] { typeof(int) }) ?? throw new MissingMethodException(rewiredPlayer.Name, "GetButton(int)");
            _hasKeyboard = Property(_playerControllers.FieldType, "hasKeyboard");
            _hasMouse = Property(_playerControllers.FieldType, "hasMouse");
            _rigidbodyRotation = Property(typeof(Rigidbody), "rotation");
            FindLookStick();
            _controlMode = Field(GameType("ControllerManager"), "controlMode");
            _postProcessingManagerType = GameType("PostProcessingManager");
            _depthOfFieldControllerType = GameType("DepthOfFieldController");
            _depthOfFieldSettings = Field(_depthOfFieldControllerType, "depthOfFieldSettings");
            _effectActive = Field(_depthOfFieldSettings.FieldType, "active");
            Type gameCollections = GameType("GameCollections");
            _gameCollectionsInstance = Property(gameCollections, "Instance");
            _allBrains = Field(gameCollections, "allBrains");
            Type brain = GameType("Brain");
            _brainCullingLayer = Field(brain, "currentCullingLayer");
            _brainImagines = Field(brain, "imagines");
            Type imagines = GameType("Imagines");
            _imaginesCamera = Field(imagines, "mainCamera");
            _imaginesObject = Field(imagines, "currentObject");
            _imaginesIdeal = Field(imagines, "currentIdeal");
            _imaginesReposition = Method(imagines, "Reposition");
            Type cullingManager = GameType("CullingManager");
            _cullingManagerInstance = Property(cullingManager, "Instance");
            _cullingManagerWake = Method(cullingManager, "WakeSpecificPerson");
            _moverType = GameType("Mover");
            _moverGoose = Field(_moverType, "goose");
            _cameraButtonsType = GameType("CameraButtons");
            _zoomPreference = Field(_cameraButtonsType, "cameraZoomPreference");
            _zoomBaseFromToggle = Field(_cameraButtonsType, "baseFromToggle");
            _zoomBlocksXray = Field(_cameraButtonsType, "blocksPropXray");
            _zoomDefault = Enum.Parse(_zoomPreference.FieldType, "Default");
            _playerControlDetailsType = GameType("PlayerControlDetails");
            _controlsPlayer = Field(_playerControlDetailsType, "player");
            _propType = GameType("Prop");
            _propIsDistant = Field(_propType, "isDistant");
            _propCachedPosition = Field(_propType, "cachedPositon");
        }

        // The game binds no look input, so a pad's right stick is read off the pad itself, through
        // Rewired's gamepad template (Rewired.IGamepadTemplate.rightStick.horizontal.value).
        private void FindLookStick()
        {
            _joysticks = Property(_playerControllers.FieldType, "Joysticks");
            Type[] listed = _joysticks.PropertyType.GetGenericArguments();
            if (listed.Length != 1) throw new MissingMemberException("Rewired's Player.controllers.Joysticks is not a list of one type, it is a " + _joysticks.PropertyType);
            _getTemplate = listed[0].GetMethod("GetTemplate", new[] { typeof(Type) }) ?? throw new MissingMethodException(listed[0].Name, "GetTemplate(Type)");
            Type gamepad = GameType("Rewired.IGamepadTemplate");
            _gamepadTemplate = new object[] { gamepad };
            _rightStick = Property(gamepad, "rightStick");
            _stickHorizontal = Property(_rightStick.PropertyType, "horizontal");
            _axisValue = Property(_stickHorizontal.PropertyType, "value");
        }

        private IList Geese()
        {
            UnityEngine.Object manager = UnityEngine.Object.FindObjectOfType(_gameManagerType);
            return manager == null ? null : (IList)_gameManagerGeese.GetValue(manager);
        }

        private object[] DepthOfFieldEffects()
        {
            UnityEngine.Object[] controllers = UnityEngine.Object.FindObjectsOfType(_depthOfFieldControllerType);
            var effects = new object[controllers.Length];
            for (int i = 0; i < controllers.Length; i++) effects[i] = _depthOfFieldSettings.GetValue(controllers[i]);
            return effects;
        }

        private IList People() => (IList)_allBrains.GetValue(_gameCollectionsInstance.GetValue(null, null));

        private bool IsAsleep(object person) => (int)_brainCullingLayer.GetValue(person) != 0;

        private void Wake(object person) =>
            _cullingManagerWake.Invoke(_cullingManagerInstance.GetValue(null, null), new[] { person });

        private bool HasKeyboard(object rewiredPlayer) => (bool)_hasKeyboard.GetValue(_playerControllers.GetValue(rewiredPlayer), null);

        private bool HasMouse(object rewiredPlayer) => (bool)_hasMouse.GetValue(_playerControllers.GetValue(rewiredPlayer), null);

        // ControllerManager.controlMode is 0 while the game takes gameplay input; a menu or a key
        // being rebound switches its gameplay key maps off.
        private bool Gameplay() => Convert.ToInt32(_controlMode.GetValue(null)) == 0;

        private bool MouseButtonHeld(MonoBehaviour goose) =>
            (bool)_gooseUseMouseAim.GetValue(goose) && (bool)_playerGetButton.Invoke(_goosePlayer.GetValue(goose), MouseMove);

        // Every pad the player holds, right stick across: -1 left to 1 right.
        private float LookStick(object rewiredPlayer)
        {
            float turn = 0f;
            foreach (object pad in (IEnumerable)_joysticks.GetValue(_playerControllers.GetValue(rewiredPlayer), null))
            {
                object template = _getTemplate.Invoke(pad, _gamepadTemplate);
                if (template == null) continue;
                object across = _stickHorizontal.GetValue(_rightStick.GetValue(template, null), null);
                turn += GooseControls.Stick((float)_axisValue.GetValue(across, null));
            }
            return Mathf.Clamp(turn, -1f, 1f);
        }
    }
}
