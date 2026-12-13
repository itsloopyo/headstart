; SPDX-License-Identifier: LicenseRef-Headstart
; Copyright (c) 2026 itsloopyo

; A stand-in for Tauri's installer that runs src-tauri/installer-hooks.nsh. Built and run by
; scripts/test-installer-hooks.ps1 against scratch folders (/S /D=<folder>). Built with /DPASSIVE
; it shows its progress page and, under /P, closes it on success as Tauri's does. /UPDATE is read
; as Tauri's installer reads it.
;   no /HOOK=      PREINSTALL, a "new build" of backend\ (unreal: manifest and one profile;
;                  unity: manifest), POSTINSTALL
;   /HOOK=PREUNINSTALL, /HOOK=POSTUNINSTALL   that hook alone, as the uninstaller runs it
;   /HOOK=UNINSTALL                           both, closing the window after them

Unicode true
!include LogicLib.nsh
!include FileFunc.nsh
!include WordFunc.nsh
!define MAINBINARYNAME "headstart-hooks-test-not-running"
!define PRODUCTNAME "Headstart hooks test"
Name "${PRODUCTNAME}"
OutFile "${OUTFILE}"
RequestExecutionLevel user
; The installer's version, which it compares with the one registered as installed.
!ifndef VERSION
  !define VERSION 2.0.5.0
!endif
VIProductVersion "${VERSION}"
VIAddVersionKey "FileVersion" "${VERSION}"
InstallDir "$TEMP\headstart-hooks-test-default"
!ifdef PASSIVE
  Page instfiles
!else
  SilentInstall silent
!endif

; Tauri's installer declares these.
Var UpdateMode
Var PassiveMode

; Tauri's macro (utils.nsh) closes Headstart. Here it leaves headstart-was-closed in the install
; folder, so a test can tell whether an install got that far.
!macro CheckIfAppIsRunning executableName productName
  FileOpen $R9 "$INSTDIR\headstart-was-closed" w
  FileClose $R9
!macroend

!define HEADSTART_CONTENT "$INSTDIR\data\content"
!define HEADSTART_UNINSTALL "Software\headstart-hooks-test"
!define HEADSTART_CAMERA "$INSTDIR\camera"
!define HEADSTART_CAMERA_ROOT HKCU
!define HEADSTART_CAMERA_CLASS "Software\Classes\CLSID\{0F3B7C1E-5A0D-4C55-9D0B-6E1B7A2F4C11}"
!define HEADSTART_CAMERA_CLASS_1 "Software\Classes\CLSID\{0F3B7C1E-5A0D-4C55-9D0B-6E1B7A2F4C12}"
!define HEADSTART_AS_ADMIN "open"
!include "${HOOKS}"

Function .onGUIInit
  Call "${MUI_CUSTOMFUNCTION_GUIINIT}"
FunctionEnd

Function RunPreUninstall
  !insertmacro NSIS_HOOK_PREUNINSTALL
FunctionEnd

Function RunPostUninstall
  !insertmacro NSIS_HOOK_POSTUNINSTALL
FunctionEnd

Section Install
  StrCpy $UpdateMode 0
  StrCpy $PassiveMode 0
  ${GetParameters} $0
  ClearErrors
  ${GetOptions} $0 "/UPDATE" $1
  ${IfNot} ${Errors}
    StrCpy $UpdateMode 1
  ${EndIf}
  ClearErrors
  ${GetOptions} $0 "/P" $1
  ${IfNot} ${Errors}
    StrCpy $PassiveMode 1
  ${EndIf}
  ClearErrors
  ${GetOptions} $0 "/HOOK=" $1
  ${If} $1 == "PREUNINSTALL"
    Call RunPreUninstall
    Return
  ${ElseIf} $1 == "UNINSTALL"
    Call RunPreUninstall
    Call RunPostUninstall
    SetAutoClose true
    Return
  ${ElseIf} $1 == "POSTUNINSTALL"
    Call RunPostUninstall
    Return
  ${EndIf}
  SetOutPath $INSTDIR
  FileOpen $1 "$INSTDIR\ran-with" w
  FileWrite $1 $0
  FileClose $1
  !insertmacro NSIS_HOOK_PREINSTALL
  CreateDirectory "$INSTDIR\backend\unreal\profiles"
  CreateDirectory "$INSTDIR\backend\unity"
  FileOpen $0 "$INSTDIR\backend\unreal\manifest.toml" w
  FileWrite $0 "new"
  FileClose $0
  FileOpen $0 "$INSTDIR\backend\unreal\profiles\Kept.toml" w
  FileWrite $0 "new"
  FileClose $0
  FileOpen $0 "$INSTDIR\backend\unity\manifest.toml" w
  FileWrite $0 "new"
  FileClose $0
  !insertmacro NSIS_HOOK_POSTINSTALL
  ${If} $PassiveMode = 1
    SetAutoClose true
  ${EndIf}
SectionEnd
