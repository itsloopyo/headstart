; SPDX-License-Identifier: LicenseRef-Headstart
; Copyright (c) 2026 itsloopyo

; A stand-in for Tauri's installer that runs src-tauri/installer-hooks.nsh. Built and run by
; scripts/test-installer-hooks.ps1 against scratch folders (/S /D=<folder>).
;   no /HOOK=      PREINSTALL, a "new build" of backend\ (unreal: manifest and one profile;
;                  unity: manifest), POSTINSTALL
;   /HOOK=PREUNINSTALL, /HOOK=POSTUNINSTALL   that hook alone, as the uninstaller runs it

Unicode true
!include LogicLib.nsh
!include FileFunc.nsh
!define MAINBINARYNAME "headstart-hooks-test-not-running"
!define PRODUCTNAME "Headstart hooks test"
Name "${PRODUCTNAME}"
OutFile "${OUTFILE}"
RequestExecutionLevel user
InstallDir "$TEMP\headstart-hooks-test-default"
SilentInstall silent

; Tauri's installer declares these.
Var UpdateMode
Var PassiveMode

; Tauri's macro (utils.nsh) closes Headstart. Here it leaves headstart-was-closed in the install
; folder, so a test can tell whether an install got that far.
!macro CheckIfAppIsRunning executableName productName
  FileOpen $R9 "$INSTDIR\headstart-was-closed" w
  FileClose $R9
!macroend

!include "${HOOKS}"

Section Install
  StrCpy $UpdateMode 0
  StrCpy $PassiveMode 0
  ${GetParameters} $0
  ClearErrors
  ${GetOptions} $0 "/HOOK=" $1
  ${If} $1 == "PREUNINSTALL"
    !insertmacro NSIS_HOOK_PREUNINSTALL
    Return
  ${ElseIf} $1 == "POSTUNINSTALL"
    !insertmacro NSIS_HOOK_POSTUNINSTALL
    Return
  ${EndIf}
  SetOutPath $INSTDIR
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
SectionEnd
