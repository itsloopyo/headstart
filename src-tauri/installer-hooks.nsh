; SPDX-License-Identifier: LicenseRef-Headstart
; Copyright (c) 2026 itsloopyo

; Headstart's NSIS installer hooks (bundle.windows.nsis.installerHooks in tauri.conf.json).
;
; An install replaces backend\ whole. Tauri's installer writes only the files the new build
; ships, so a profile or backend a later build drops would otherwise stay in an upgraded
; install and still load. A game's settings file lives in %AppData%\com.cameraunlock.desktop\games now
; (crates/headstart-core/src/game_files.rs); one an earlier build left in backend\<name>\ as
; UniversalHeadTracking.<exe>.ini is carried over into the backends the new build still has, so
; Headstart can move it there the next time it loads that backend into the game
; (take_old_settings). A dropped backend's are listed in the install log and go with it.
;
; PREINSTALL moves backend\ aside to backend.old. A running game has a backend DLL from there
; loaded, and Windows can refuse the move then; when the move fails the installer asks to close
; any game Headstart loaded into and retry (a silent install fails, as does an /UPDATE one
; while Headstart still waits on it). POSTINSTALL copies the settings files into the
; new backend\, then moves backend.old to a fresh backend.remove.<n> and deletes it; whatever a
; process still holds there stays until a later install or the uninstaller deletes it. So
; backend.old is left only by an install that did not finish: the next one keeps it as the
; settings to carry over, newer settings from backend\ copied over it first.
;
; PREINSTALL tries what can stop it before Tauri's installer closes Headstart: that backend\
; can be moved (there and back, as PREUNINSTALL does) and that headstart-cli.exe can be opened
; for writing, which Windows refuses while it runs. A Headstart updating itself starts the
; installer with /UPDATE, passive or silent, and waits on it (src-tauri/src/update/windows.rs),
; so an install that stops here leaves that Headstart running, and it reads which of the two it
; was from the exit code: 3 for backend\, 4 for headstart-cli.exe. Until Headstart is closed an
; /UPDATE install asks nothing and a failure ends it at once, since Headstart waits on it and
; says what went wrong. Once Headstart is closed nothing waits, so a passive install asks and
; shows its failures as an install run by hand does. Headstart is still running during the check, so for that
; moment it has no backend\; one the check could not move back is moved back by Headstart
; (update.rs) or by the next install.
;
; An installer run by hand over an older Headstart updates it in place. Tauri's own page
; (PageReinstall) offers to run the old uninstaller first, with that as its first choice, and the
; uninstaller deletes the webcam tracker, which an updater-only installer does not carry. So before
; any page shows, HeadstartUpdateInPlace runs this same installer again as a Headstart updating
; itself does, with /BYHAND: no Headstart waits on it, so it asks and shows its failures.
;
; PREUNINSTALL checks that backend\ can be moved before the uninstaller deletes anything, so
; the upgrade path that runs the old uninstaller first (Tauri's PageReinstall) stops on a
; running game instead of leaving no Headstart behind. The check moves backend\ to
; backend.uninstall-check and back; one that could not move it back leaves it there, and the
; next install or uninstall moves it back first.
;
; The webcam tracker runs from where Headstart unpacks it (src-tauri/src/webcam_pack.rs), so an
; install deletes the webcam\ a version before 0.1.0 left, and the webcam.pack a full installer
; left, which the installer an update runs does not carry. What Headstart downloaded for itself is in HEADSTART_CONTENT,
; which the uninstaller deletes.

!ifndef HEADSTART_CONTENT
  !define HEADSTART_CONTENT "$LOCALAPPDATA\com.cameraunlock.desktop\content"
!endif

; Where headstart-cli puts HeadStart Camera's DLL (crates/headstart-camera/src/windows/setup.rs).
!ifndef HEADSTART_CAMERA
  !define HEADSTART_CAMERA "$PROGRAMFILES64\HeadStart Camera"
!endif
; Its registration, which camera-remove deletes last.
!ifndef HEADSTART_CAMERA_CLASS
  !define HEADSTART_CAMERA_ROOT HKLM
  !define HEADSTART_CAMERA_CLASS "SOFTWARE\Classes\CLSID\{0485C20D-41F2-421A-BAB2-43C6DEB8C420}"
!endif
; v0.1.4 to v0.1.6 registered this one, which stays until sharing is set up again.
!ifndef HEADSTART_CAMERA_CLASS_1
  !define HEADSTART_CAMERA_CLASS_1 "SOFTWARE\Classes\CLSID\{5D991F2D-99F7-4A13-878F-1B0C1E57A13C}"
!endif
!ifndef HEADSTART_AS_ADMIN
  !define HEADSTART_AS_ADMIN "runas"
!endif

; Where Tauri's installer registers what it installed, which PageReinstall reads too.
!ifndef HEADSTART_UNINSTALL
  !define HEADSTART_UNINSTALL "Software\Microsoft\Windows\CurrentVersion\Uninstall\HeadStart"
!endif

; What a player reads here comes from locales/ (node scripts/locales.mjs installer writes it).
; $HeadstartWhat and $HeadstartWhere are the file and folder the messages name.
Var HeadstartWhat
Var HeadstartWhere
; 1 once PREINSTALL has closed Headstart.
Var HeadstartClosed
; 1 in an update someone started by running the installer.
Var HeadstartByHand
; 1 in an uninstall that left HeadStart Camera's DLL for Windows to delete at the next restart.
Var HeadstartCameraAtRestart
; " --firewall" in an uninstall that has HeadStart's Windows Firewall rule to take out.
Var HeadstartFirewall
!include "${__FILEDIR__}\installer-strings.nsh"

; Jumps to <label> when no one is to be asked: a silent install, or a Headstart updating itself
; that still waits on the installer.
!macro HEADSTART_IF_UNASKED label
  IfSilent ${label}
  ${If} $UpdateMode = 1
  ${AndIf} $HeadstartClosed != 1
  ${AndIf} $HeadstartByHand != 1
    Goto ${label}
  ${EndIf}
!macroend

!define HEADSTART_FAILS 0
!macro HEADSTART_FAIL_WITH code message
  !define /redef /math HEADSTART_FAILS ${HEADSTART_FAILS} + 1
  !define HEADSTART_FAIL_ID ${HEADSTART_FAILS}
  !insertmacro HEADSTART_IF_UNASKED headstart_fail_said_${HEADSTART_FAIL_ID}
  MessageBox MB_ICONSTOP|MB_OK "${message}"
  headstart_fail_said_${HEADSTART_FAIL_ID}:
  !undef HEADSTART_FAIL_ID
  DetailPrint "${message}"
  SetErrorLevel ${code}
  ; A passive install would hold its window open on the failure until it is closed, while
  ; Headstart waits on it.
  ${If} $UpdateMode = 1
  ${AndIf} $HeadstartClosed != 1
  ${AndIf} $HeadstartByHand != 1
    Quit
  ${EndIf}
  Abort "${message}"
!macroend

!macro HEADSTART_FAIL message
  !insertmacro HEADSTART_FAIL_WITH 2 "${message}"
!macroend

; Moves $INSTDIR\<from> to $INSTDIR\<to>. While it does not move (as can happen while a game has
; a backend from it loaded),
; asks to close the game and retry; Cancel, or an install no one is asked in, fails it.
!define HEADSTART_MOVES 0
!macro HEADSTART_MOVE from to
  ; Labels are unique per use: a counter, since ${__LINE__} is one line for every use made
  ; through another macro.
  !define /redef /math HEADSTART_MOVES ${HEADSTART_MOVES} + 1
  !define HEADSTART_ID ${HEADSTART_MOVES}
  StrCpy $HeadstartWhat "$INSTDIR\${from}"
  headstart_move_${HEADSTART_ID}:
  ClearErrors
  Rename "$INSTDIR\${from}" "$INSTDIR\${to}"
  ${If} ${Errors}
  ${OrIf} ${FileExists} "$INSTDIR\${from}\*.*"
    !insertmacro HEADSTART_IF_UNASKED headstart_move_fail_${HEADSTART_ID}
    MessageBox MB_ICONEXCLAMATION|MB_RETRYCANCEL "$(headstart_files_in_use)" IDRETRY headstart_move_${HEADSTART_ID}
    headstart_move_fail_${HEADSTART_ID}:
    !insertmacro HEADSTART_FAIL "$(headstart_files_in_use_failed)"
  ${EndIf}
  !undef HEADSTART_ID
!macroend

; Moves $INSTDIR\<from> to a backend.remove.<n> not in use yet and deletes that; a process
; holding a file in it keeps it until a later install or the uninstaller deletes it.
!macro HEADSTART_DISCARD from
  StrCpy $R9 1
  ${DoWhile} ${FileExists} "$INSTDIR\backend.remove.$R9\*.*"
    IntOp $R9 $R9 + 1
  ${Loop}
  !insertmacro HEADSTART_MOVE "${from}" "backend.remove.$R9"
  RMDir /r "$INSTDIR\backend.remove.$R9"
  ${If} ${FileExists} "$INSTDIR\backend.remove.$R9\*.*"
    DetailPrint "A running game still holds files in $INSTDIR\backend.remove.$R9; the next install deletes it."
  ${EndIf}
!macroend

; Deletes every backend.remove.<n> that nothing holds any more.
!macro HEADSTART_DELETE_DISCARDED
  FindFirst $R7 $R8 "$INSTDIR\backend.remove.*"
  ${DoWhile} $R8 != ""
    RMDir /r "$INSTDIR\$R8"
    FindNext $R7 $R8
  ${Loop}
  FindClose $R7
!macroend

; Copies each backend\<name>\UniversalHeadTracking.*.ini in $INSTDIR\<from> to $INSTDIR\<to>\<name>,
; for the <name>s that have <need> in <to> ("*.*" for any folder). A settings file left behind
; is listed in the install log; one that does not copy fails the install with <from> kept.
!macro HEADSTART_CARRY_SETTINGS from to need
  FindFirst $R5 $R6 "$INSTDIR\${from}\*"
  ${DoWhile} $R6 != ""
    ${If} $R6 != "."
    ${AndIf} $R6 != ".."
    ${AndIf} ${FileExists} "$INSTDIR\${from}\$R6\*.*"
      FindFirst $R3 $R4 "$INSTDIR\${from}\$R6\UniversalHeadTracking.*.ini"
      ${DoWhile} $R4 != ""
        ${If} ${FileExists} "$INSTDIR\${to}\$R6\${need}"
          CreateDirectory "$INSTDIR\${to}\$R6"
          ClearErrors
          CopyFiles /SILENT "$INSTDIR\${from}\$R6\$R4" "$INSTDIR\${to}\$R6\$R4"
          ${If} ${Errors}
          ${OrIfNot} ${FileExists} "$INSTDIR\${to}\$R6\$R4"
            FindClose $R3
            FindClose $R5
            StrCpy $HeadstartWhat "$INSTDIR\${from}\$R6\$R4"
            StrCpy $HeadstartWhere "$INSTDIR\${to}\$R6"
            !insertmacro HEADSTART_FAIL "$(headstart_settings_not_copied)"
          ${EndIf}
        ${Else}
          DetailPrint "${to} has no $R6 backend, so the game settings $R4 in ${from}\$R6 are dropped."
        ${EndIf}
        FindNext $R3 $R4
      ${Loop}
      FindClose $R3
    ${EndIf}
    FindNext $R5 $R6
  ${Loop}
  FindClose $R5
!macroend

; Moves backend.uninstall-check back to backend\ when an uninstaller's check moved it there and
; could not move it back. An installer from before this hook lays a fresh backend\ beside it,
; and while both are there the check's first move can never succeed; settings changed in that
; backend\ are newer, as in a backend\ beside backend.old.
!macro HEADSTART_RESTORE_CHECKED
  ${If} ${FileExists} "$INSTDIR\backend.uninstall-check\*.*"
    ${If} ${FileExists} "$INSTDIR\backend\*.*"
      !insertmacro HEADSTART_CARRY_SETTINGS "backend" "backend.uninstall-check" "*.*"
      !insertmacro HEADSTART_DISCARD "backend"
    ${EndIf}
    !insertmacro HEADSTART_MOVE "backend.uninstall-check" "backend"
  ${EndIf}
!macroend

!macro HEADSTART_BACKEND_MOVABLE
  ; A backend.uninstall-check already there is put right after Headstart is closed.
  ${If} ${FileExists} "$INSTDIR\backend\*.*"
  ${AndIfNot} ${FileExists} "$INSTDIR\backend.uninstall-check\*.*"
    StrCpy $HeadstartWhat "$INSTDIR\backend"
    headstart_backend_check:
    ClearErrors
    Rename "$INSTDIR\backend" "$INSTDIR\backend.uninstall-check"
    ${If} ${Errors}
    ${OrIf} ${FileExists} "$INSTDIR\backend\*.*"
      !insertmacro HEADSTART_IF_UNASKED headstart_backend_fail
      MessageBox MB_ICONEXCLAMATION|MB_RETRYCANCEL "$(headstart_files_in_use)" IDRETRY headstart_backend_check
      headstart_backend_fail:
      !insertmacro HEADSTART_FAIL_WITH 3 "$(headstart_files_in_use_failed)"
    ${EndIf}
    !insertmacro HEADSTART_MOVE "backend.uninstall-check" "backend"
  ${EndIf}
!macroend

!macro HEADSTART_CLI_REPLACEABLE
  ${If} ${FileExists} "$INSTDIR\headstart-cli.exe"
    StrCpy $HeadstartWhat "$INSTDIR\headstart-cli.exe"
    headstart_cli_check:
    ClearErrors
    FileOpen $R9 "$INSTDIR\headstart-cli.exe" a
    ${If} ${Errors}
      !insertmacro HEADSTART_IF_UNASKED headstart_cli_fail
      MessageBox MB_ICONEXCLAMATION|MB_RETRYCANCEL "$(headstart_cli_in_use)" IDRETRY headstart_cli_check
      headstart_cli_fail:
      !insertmacro HEADSTART_FAIL_WITH 4 "$(headstart_cli_in_use_failed)"
    ${EndIf}
    FileClose $R9
  ${EndIf}
!macroend

; Ends the Headstart that runs this installer to update itself and waits on it. Windows' Restart
; Manager, which CheckIfAppIsRunning closes Headstart with, asks first and kills it when it does
; not answer, which took 35 seconds in all four self-updates one PC had logged by 0.1.3. It has
; nothing left to do by then: it stops the webcam and mouse look and saves its window's place
; before it starts the installer.
; Only the process that started this one, and only when it is this folder's Headstart.
!macro HEADSTART_END_WAITING
  ; PROCESS_BASIC_INFORMATION, in a 32-bit process: the parent's process id is the last field.
  System::Call '*(i, i, i, i, i, i) p .R0'
  System::Call 'ntdll::NtQueryInformationProcess(p -1, i 0, p R0, i 24, p 0) i .R1'
  System::Call '*$R0(i, i, i, i, i, i .R2)'
  System::Free $R0
  ${If} $R1 = 0
    ; PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE
    System::Call 'kernel32::OpenProcess(i 0x101001, i 0, i R2) p .R0'
    ${If} $R0 P<> 0
      System::Call 'kernel32::QueryFullProcessImageNameW(p R0, i 0, w .R3, *i ${NSIS_MAX_STRLEN}) i .R1'
      ${If} $R1 <> 0
      ${AndIf} $R3 == "$INSTDIR\${MAINBINARYNAME}.exe"
        System::Call 'kernel32::TerminateProcess(p R0, i 0)'
        System::Call 'kernel32::WaitForSingleObject(p R0, i 5000)'
      ${EndIf}
      System::Call 'kernel32::CloseHandle(p R0)'
    ${EndIf}
  ${EndIf}
!macroend

!define MUI_CUSTOMFUNCTION_GUIINIT HeadstartUpdateInPlace
Function HeadstartUpdateInPlace
  ${GetOptions} $CMDLINE "/P" $R0
  ${IfNot} ${Errors}
    Return
  ${EndIf}
  ${GetOptions} $CMDLINE "/UPDATE" $R0
  ${IfNot} ${Errors}
    Return
  ${EndIf}
  ReadRegStr $R2 HKCU "${HEADSTART_UNINSTALL}" "DisplayVersion"
  ${If} $R2 == ""
    Return
  ${EndIf}
  ClearErrors
  GetDLLVersion "$EXEPATH" $R0 $R1
  ${If} ${Errors}
    Return
  ${EndIf}
  IntOp $R3 $R0 >> 16
  IntOp $R4 $R0 & 0xFFFF
  IntOp $R5 $R1 >> 16
  ${VersionCompare} "$R3.$R4.$R5" $R2 $R0
  ${If} $R0 = 1
    ClearErrors
    ExecWait '"$EXEPATH" /P /UPDATE /R /BYHAND /D=$INSTDIR' $R0
    ; One Windows would not start leaves this run to show its pages.
    ${If} ${Errors}
      Return
    ${EndIf}
    SetErrorLevel $R0
    Quit
  ${EndIf}
FunctionEnd

!macro NSIS_HOOK_PREINSTALL
  ${GetOptions} $CMDLINE "/BYHAND" $R9
  ${IfNot} ${Errors}
    StrCpy $HeadstartByHand 1
  ${EndIf}
  ${If} $INSTDIR == ""
    !insertmacro HEADSTART_FAIL "$(headstart_no_folder)"
  ${EndIf}
  !insertmacro HEADSTART_BACKEND_MOVABLE
  !insertmacro HEADSTART_CLI_REPLACEABLE
  ; Headstart writes the settings files; it must be closed before they are moved.
  ${If} $UpdateMode = 1
    !insertmacro HEADSTART_END_WAITING
  ${EndIf}
  !insertmacro CheckIfAppIsRunning "${MAINBINARYNAME}.exe" "${PRODUCTNAME}"
  StrCpy $HeadstartClosed 1
  !insertmacro HEADSTART_DELETE_DISCARDED
  !insertmacro HEADSTART_RESTORE_CHECKED
  ${If} ${FileExists} "$INSTDIR\backend.old\*.*"
    ; An earlier install stopped after moving the old backend aside. backend.old holds the
    ; settings from before it; backend\ holds what that install copied, and any settings
    ; changed since, which are newer.
    ${If} ${FileExists} "$INSTDIR\backend\*.*"
      !insertmacro HEADSTART_CARRY_SETTINGS "backend" "backend.old" "*.*"
      !insertmacro HEADSTART_DISCARD "backend"
    ${EndIf}
  ${ElseIf} ${FileExists} "$INSTDIR\backend\*.*"
    !insertmacro HEADSTART_MOVE "backend" "backend.old"
  ${EndIf}
  RMDir /r "$INSTDIR\webcam"
  Delete "$INSTDIR\webcam.pack"
!macroend

!macro NSIS_HOOK_POSTINSTALL
  ; The uninstaller asks for a language when none is kept here, which the installer's pages do
  ; and a silent install does not. An update also moves the uninstaller to Windows' language now.
  !ifdef MUI_LANGDLL_REGISTRY_KEY
    WriteRegStr ${MUI_LANGDLL_REGISTRY_ROOT} "${MUI_LANGDLL_REGISTRY_KEY}" "${MUI_LANGDLL_REGISTRY_VALUENAME}" $LANGUAGE
  !endif
  ${If} ${FileExists} "$INSTDIR\backend.old\*.*"
    !insertmacro HEADSTART_CARRY_SETTINGS "backend.old" "backend" "manifest.toml"
    !insertmacro HEADSTART_DISCARD "backend.old"
  ${EndIf}
!macroend

; Only a player who let HeadStart through Windows Firewall has a rule to take out, and reading the
; rules asks for nothing.
!macro HEADSTART_FIND_FIREWALL_RULE
  StrCpy $HeadstartFirewall ""
  ${If} $UpdateMode <> 1
    nsExec::ExecToStack '"$INSTDIR\headstart-cli.exe" firewall-check'
    Pop $HeadstartWhat
    Pop $HeadstartWhere
    StrCpy $HeadstartWhere $HeadstartWhere 4
    ${If} $HeadstartWhat == 0
    ${AndIf} $HeadstartWhere == "rule"
      StrCpy $HeadstartFirewall " --firewall"
    ${EndIf}
  ${EndIf}
!macroend

; With the camera set up as well, camera-remove takes the rule out (HEADSTART_REMOVE_CAMERA), so
; Windows asks for an administrator once. With the prompt refused the rule stays, and lets
; nothing in: it names a program that is gone.
!macro HEADSTART_REMOVE_FIREWALL_RULE
  ${If} $HeadstartFirewall != ""
  ${AndIfNot} ${FileExists} "${HEADSTART_CAMERA}\*.*"
    ; As for the camera below: Cancel here leaves HeadStart with its rule.
    !insertmacro CheckIfAppIsRunning "$INSTDIR\${MAINBINARYNAME}.exe" "${PRODUCTNAME}"
    DetailPrint "Removing HeadStart's Windows Firewall rule"
    ClearErrors
    ExecShellWait "${HEADSTART_AS_ADMIN}" "$INSTDIR\headstart-cli.exe" "firewall-remove" SW_HIDE
    ${If} ${Errors}
      DetailPrint "HeadStart's Windows Firewall rule was not removed"
    ${EndIf}
  ${EndIf}
!macroend

; HeadStart Camera's DLL and its registration are under Program Files and HKLM, so taking them
; out asks for an administrator. Only a player who turned sharing on has them. It runs here, as
; headstart-cli.exe is gone by POSTUNINSTALL. With the prompt refused they stay: the DLL is then
; registered and never loaded, as only Headstart asks Windows for the camera.
!macro HEADSTART_REMOVE_CAMERA
  ${If} $UpdateMode <> 1
  ${AndIf} ${FileExists} "${HEADSTART_CAMERA}\*.*"
    ; Tauri's uninstaller closes Headstart after PREUNINSTALL, and a Headstart that is sharing has
    ; Windows hold the DLL. Cancel here leaves all of Headstart in place, the camera with it.
    !insertmacro CheckIfAppIsRunning "$INSTDIR\${MAINBINARYNAME}.exe" "${PRODUCTNAME}"
    DetailPrint "Removing HeadStart Camera"
    ClearErrors
    ExecShellWait "${HEADSTART_AS_ADMIN}" "$INSTDIR\headstart-cli.exe" "camera-remove$HeadstartFirewall" SW_HIDE
    ${If} ${Errors}
      DetailPrint "HeadStart Camera was not removed"
    ${ElseIf} ${FileExists} "${HEADSTART_CAMERA}\*.*"
      ; An elevated program's exit code does not come back here. camera-remove deletes the
      ; registration once the files are gone or Windows has them to delete at the next restart.
      SetRegView 64
      ReadRegStr $HeadstartWhere ${HEADSTART_CAMERA_ROOT} "${HEADSTART_CAMERA_CLASS}\InprocServer32" ""
      ${If} $HeadstartWhere == ""
        ReadRegStr $HeadstartWhere ${HEADSTART_CAMERA_ROOT} "${HEADSTART_CAMERA_CLASS_1}\InprocServer32" ""
      ${EndIf}
      SetRegView lastused
      ${If} $HeadstartWhere == ""
        StrCpy $HeadstartCameraAtRestart 1
      ${Else}
        DetailPrint "HeadStart Camera was not removed"
      ${EndIf}
    ${EndIf}
  ${EndIf}
!macroend

; The plugin Euro Truck Simulator 2 and American Truck Simulator load themselves, which only a
; running HeadStart takes out otherwise. TruckersMP bans for it, so none is left behind.
!macro HEADSTART_REMOVE_PLUGINS
  ${If} $UpdateMode <> 1
    nsExec::ExecToStack '"$INSTDIR\headstart-cli.exe" plugin-remove'
    Pop $HeadstartWhat
    Pop $HeadstartWhere
    StrCpy $HeadstartWhat $HeadstartWhere 5
    ${If} $HeadstartWhat == "kept "
      StrCpy $HeadstartWhere $HeadstartWhere "" 5
      DetailPrint "$(headstart_plugin_left)"
      MessageBox MB_ICONEXCLAMATION|MB_OK "$(headstart_plugin_left)" /SD IDOK
    ${EndIf}
  ${EndIf}
!macroend

!macro NSIS_HOOK_PREUNINSTALL
  !insertmacro HEADSTART_RESTORE_CHECKED
  ${If} ${FileExists} "$INSTDIR\backend\*.*"
    !insertmacro HEADSTART_MOVE "backend" "backend.uninstall-check"
    !insertmacro HEADSTART_MOVE "backend.uninstall-check" "backend"
  ${EndIf}
  !insertmacro HEADSTART_FIND_FIREWALL_RULE
  !insertmacro HEADSTART_REMOVE_FIREWALL_RULE
  !insertmacro HEADSTART_REMOVE_CAMERA
  !insertmacro HEADSTART_REMOVE_PLUGINS
!macroend

!macro NSIS_HOOK_POSTUNINSTALL
  ; The settings files in backend\ stay for a later install, as Tauri's uninstaller leaves them.
  ${If} $UpdateMode <> 1
    RMDir /r "$INSTDIR\backend.old"
    !insertmacro HEADSTART_DELETE_DISCARDED
    RMDir /r "${HEADSTART_CONTENT}.remove"
    ; Windows can refuse the move while a game has a file from there open, and then it all stays.
    ClearErrors
    Rename "${HEADSTART_CONTENT}" "${HEADSTART_CONTENT}.remove"
    ${IfNot} ${Errors}
      RMDir /r "${HEADSTART_CONTENT}.remove"
    ${EndIf}
  ${EndIf}
  ${If} $HeadstartCameraAtRestart = 1
    StrCpy $HeadstartWhere "${HEADSTART_CAMERA}"
    DetailPrint "$(headstart_camera_at_restart)"
    MessageBox MB_ICONINFORMATION|MB_OK "$(headstart_camera_at_restart)" /SD IDOK
  ${EndIf}
!macroend
