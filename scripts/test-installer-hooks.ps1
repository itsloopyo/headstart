# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Tests src-tauri/installer-hooks.nsh: builds scripts/installer-hooks-test.nsi with the NSIS
# scripts/fetch-nsis.mjs keeps in vendor\nsis (the one Tauri builds the installer with), runs it
# silently against scratch install folders and checks that backend\ is replaced whole and each
# game's settings file is carried over.

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$repo = Split-Path -Parent $PSScriptRoot
$makensis = Join-Path $repo 'vendor\nsis\makensis.exe'
if (-not (Test-Path $makensis)) {
    throw "No NSIS at $makensis. 'pixi run test-installer' fetches it first, and 'pixi run fetch-nsis' fetches it alone."
}

# Chinese, Russian, Japanese, Korean, Thai and Turkish letters, which no one ANSI code page but
# UTF-8 spells. As codes: Windows PowerShell reads a script with no byte order mark as ANSI.
$mixed = -join [char[]](0x6E38, 0x620F, 0x20, 0x0438, 0x0433, 0x20, 0x30B2, 0x30E0, 0x20, 0xAC8C, 0xC784, 0x20, 0x0E40, 0x0E01, 0x20, 0x0131, 0x011F, 0x0130)
$work = Join-Path ([IO.Path]::GetTempPath()) ("headstart-hooks-test-" + [Guid]::NewGuid().ToString('N') + " $mixed")
# The registry keys below are the same for every run on this PC, so a second run waits for the first.
$turn = [Threading.Mutex]::new($false, 'Local\headstart-installer-hooks-test')
try {
    if (-not $turn.WaitOne([TimeSpan]::FromMinutes(10))) { throw 'another run of this test has not ended in 10 minutes' }
} catch [Threading.AbandonedMutexException] {
    # A run that was ended leaves its turn to this one.
}
New-Item -ItemType Directory $work | Out-Null
$failures = [Collections.Generic.List[string]]::new()
function Check([bool]$ok, [string]$what) {
    if ($ok) { Write-Host "  ok    $what" } else { Write-Host "  FAIL  $what"; $failures.Add($what) }
}
function Put([string]$path, [string]$text) {
    New-Item -ItemType Directory -Force (Split-Path -Parent $path) | Out-Null
    [IO.File]::WriteAllText($path, $text)
}
function Text([string]$path) { if (Test-Path $path) { [IO.File]::ReadAllText($path) } else { $null } }

try {
    $exe = Join-Path $work 'hooks-test.exe'
    & $makensis /V2 "/DOUTFILE=$exe" "/DHOOKS=$(Join-Path $repo 'src-tauri\installer-hooks.nsh')" (Join-Path $PSScriptRoot 'installer-hooks-test.nsi')
    if ($LASTEXITCODE -ne 0) { throw "makensis failed ($LASTEXITCODE)" }
    $passiveExe = Join-Path $work 'hooks-test-passive.exe'
    & $makensis /V2 /DPASSIVE "/DOUTFILE=$passiveExe" "/DHOOKS=$(Join-Path $repo 'src-tauri\installer-hooks.nsh')" (Join-Path $PSScriptRoot 'installer-hooks-test.nsi')
    if ($LASTEXITCODE -ne 0) { throw "makensis failed ($LASTEXITCODE)" }

    function Install([string]$dir, [string]$hook = '', [switch]$update) {
        $installerArgs = @('/S')
        if ($update) { $installerArgs += '/UPDATE' }
        if ($hook) { $installerArgs += "/HOOK=$hook" }
        $installerArgs += "/D=$dir"
        $p = Start-Process -FilePath $exe -ArgumentList $installerArgs -Wait -PassThru
        return $p.ExitCode
    }
    # As a Headstart updating itself runs the installer with its window up: /P /UPDATE. One still
    # running after 30 s is waiting on a click (a prompt, or a failure left on screen), and is
    # ended and counts as 'hung'. It runs on a desktop of its own, so its windows and message
    # boxes never reach the screen of whoever runs the tests, and nobody can click them away.
    Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;
public static class HooksTestDesktop {
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct StartupInfo {
        public int cb; public string reserved; public string desktop; public string title;
        public int x, y, width, height, columns, rows, fill, flags;
        public short show, reserved2; public IntPtr reserved3, input, output, error;
    }
    [StructLayout(LayoutKind.Sequential)]
    struct ProcessInfo { public IntPtr process, thread; public int id, threadId; }
    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr CreateDesktopW(string name, IntPtr device, IntPtr mode, uint flags, uint access, IntPtr attributes);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool CreateProcessW(string application, StringBuilder command, IntPtr processAttributes, IntPtr threadAttributes,
        bool inherit, uint flags, IntPtr environment, string directory, ref StartupInfo startup, out ProcessInfo info);
    [DllImport("kernel32.dll")] static extern uint WaitForSingleObject(IntPtr handle, uint ms);
    [DllImport("kernel32.dll")] static extern bool GetExitCodeProcess(IntPtr process, out uint code);
    [DllImport("kernel32.dll")] static extern bool TerminateProcess(IntPtr process, uint code);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
    const string Name = "headstart-hooks-test";
    static IntPtr desktop;
    delegate bool WindowProc(IntPtr window, IntPtr parameter);
    [DllImport("user32.dll", SetLastError = true)] static extern bool SetThreadDesktop(IntPtr desktop);
    [DllImport("user32.dll")] static extern bool EnumWindows(WindowProc proc, IntPtr parameter);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window, out int id);
    [DllImport("user32.dll")] static extern IntPtr GetDlgItem(IntPtr dialog, int id);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr SendMessageTimeoutW(IntPtr window, uint message, IntPtr w, StringBuilder text, uint flags, uint ms, out IntPtr result);
    // What the message boxes of the last run that was ended said.
    public static string Said = "";
    static void Read(int process) {
        var said = new StringBuilder();
        // Windows on another desktop take messages only from a thread that is on it.
        var reader = new System.Threading.Thread(() => {
            if (!SetThreadDesktop(desktop)) return;
            EnumWindows((window, _) => {
                int owner;
                GetWindowThreadProcessId(window, out owner);
                IntPtr label = owner == process ? GetDlgItem(window, 0xFFFF) : IntPtr.Zero;
                if (label != IntPtr.Zero) {
                    var text = new StringBuilder(2048);
                    IntPtr length;
                    SendMessageTimeoutW(label, 0x000D, (IntPtr)text.Capacity, text, 2, 5000, out length);
                    said.AppendLine(text.ToString());
                }
                return true;
            }, IntPtr.Zero);
        });
        reader.Start();
        reader.Join();
        Said = said.ToString();
    }
    // The exit code, or -1 when it was still running after `ms` and was ended.
    public static long Run(string exe, string arguments, uint ms) {
        if (desktop == IntPtr.Zero) {
            desktop = CreateDesktopW(Name, IntPtr.Zero, IntPtr.Zero, 0, 0x10000000, IntPtr.Zero);
            if (desktop == IntPtr.Zero) throw new Win32Exception();
        }
        var startup = new StartupInfo();
        startup.cb = Marshal.SizeOf(startup);
        startup.desktop = Name;
        ProcessInfo info;
        if (!CreateProcessW(exe, new StringBuilder("\"" + exe + "\" " + arguments), IntPtr.Zero, IntPtr.Zero, false, 0, IntPtr.Zero, null, ref startup, out info))
            throw new Win32Exception();
        CloseHandle(info.thread);
        try {
            Said = "";
            if (WaitForSingleObject(info.process, ms) != 0) {
                Read(info.id);
                TerminateProcess(info.process, 1);
                WaitForSingleObject(info.process, 0xFFFFFFFF);
                return -1;
            }
            uint code;
            if (!GetExitCodeProcess(info.process, out code)) throw new Win32Exception();
            return code;
        } finally {
            CloseHandle(info.process);
        }
    }
}
'@
    # The installer as double-clicking it runs it, without /P or /UPDATE. A run with pages never
    # closes by itself, so it counts as 'hung'; what it started is ended with it.
    function Install-ByHand([string]$dir) {
        $code = [HooksTestDesktop]::Run($passiveExe, "/D=$dir", 30000)
        if ($code -eq -1) {
            Get-Process | Where-Object { $_.Path -eq $passiveExe } | ForEach-Object { Stop-Game $_ }
            return 'hung'
        }
        return [int]$code
    }
    function Install-Update([string]$dir) {
        $code = [HooksTestDesktop]::Run($passiveExe, "/P /UPDATE /D=$dir", 30000)
        if ($code -eq -1) { return 'hung' }
        return [int]$code
    }
    function Leftovers([string]$dir) {
        @(Get-ChildItem $dir -Directory | Where-Object { $_.Name -like 'backend.*' } | ForEach-Object Name)
    }
    # A process that loads a copy of a system DLL from <dll> and opens <log> as the backend's
    # log does (cameraunlock-core file_log.cpp: write, read sharing only), as a game does.
    function Start-Game([string]$dll, [string]$log) {
        # Both go inside single quotes below, and a temp folder can hold one (a user named O'Brien).
        $dllText = $dll.Replace("'", "''")
        $logText = $log.Replace("'", "''")
        # The process says when it holds both. Its module list cannot tell: read before the
        # loader has built it, it fails with ERROR_PARTIAL_COPY, and PowerShell gives $null.
        $testPid = $PID
        $readyName = 'Local\headstart-hooks-test-' + [Guid]::NewGuid().ToString('N')
        $ready = [Threading.EventWaitHandle]::new($false, 'ManualReset', $readyName)
        try {
            $h = Start-Process powershell -PassThru -WindowStyle Hidden -ArgumentList '-NoProfile', '-Command',
                "`$ErrorActionPreference = 'Stop'; Add-Type -Name K -Namespace W -MemberDefinition '[DllImport(\`"kernel32\`")] public static extern System.IntPtr LoadLibraryW([MarshalAs(UnmanagedType.LPWStr)] string p);'; if ([W.K]::LoadLibraryW('$dllText') -eq [IntPtr]::Zero) { exit 3 }; `$f = if ('$logText') { [IO.File]::Open('$logText', 'Create', 'Write', 'Read') }; [void][Threading.EventWaitHandle]::OpenExisting('$readyName').Set(); (Get-Process -Id $testPid).WaitForExit()"
            # Without a handle taken while it runs, a process object reports no exit code.
            $null = $h.Handle
            $what = if ($log) { "loaded $dll and opened $log" } else { "loaded $dll" }
            $deadline = (Get-Date).AddSeconds(60)
            while (-not $ready.WaitOne(200)) {
                if ($h.HasExited) { throw "the test process exited with code $($h.ExitCode) before it had $what" }
                if ((Get-Date) -gt $deadline) { Stop-Game $h; throw "the test process had not $what after 60 s" }
            }
        } finally {
            $ready.Dispose()
        }
        return $h
    }
    function Stop-Game($h) {
        Stop-Process -Id $h.Id -Force -ErrorAction SilentlyContinue
        $h.WaitForExit()
    }
    $systemDll = Join-Path $env:SystemRoot 'System32\version.dll'

    Write-Host 'a fresh install'
    $d = Join-Path $work 'fresh'
    Check ((Install $d) -eq 0) 'exits 0'
    Check (Test-Path "$d\headstart-was-closed") 'Headstart is closed on the way'
    Check ((Text "$d\backend\unreal\manifest.toml") -eq 'new') 'backend is written'
    Check (@(Leftovers $d).Count -eq 0) 'no backend.old or backend.remove.<n>'

    Write-Host 'an upgrade'
    $d = Join-Path $work 'upgrade'
    Put "$d\backend\unreal\manifest.toml" 'old'
    Put "$d\backend\unreal\profiles\Kept.toml" 'old'
    Put "$d\backend\unreal\profiles\Bodycam.toml" 'old'
    Put "$d\backend\unreal\UniversalHeadTracking.FSD-Win64-Shipping.ini" 'settings'
    Put "$d\backend\unreal\UniversalHeadTracking.FSD-Win64-Shipping.log" 'log'
    Put "$d\backend\rage\manifest.toml" 'old'
    Put "$d\backend\rage\UniversalHeadTracking.RDR2.ini" 'settings'
    Put "$d\headstart.exe" 'app'
    Put "$d\webcam\models\headshot\a.onnx" 'old'
    Put "$d\webcam.pack" 'old'
    Put "$d\data\content\webcam-abc\a.onnx" 'downloaded'
    Check ((Install $d) -eq 0) 'exits 0'
    Check (-not (Test-Path "$d\webcam")) 'the webcam tracker the new build does not carry is gone'
    Check (-not (Test-Path "$d\webcam.pack")) 'and so is the pack of it'
    Check ((Text "$d\data\content\webcam-abc\a.onnx") -eq 'downloaded') 'what Headstart downloaded is left alone'
    Check (-not (Test-Path "$d\backend\unreal\profiles\Bodycam.toml")) 'a profile the new build dropped is gone'
    Check ((Text "$d\backend\unreal\profiles\Kept.toml") -eq 'new') 'a profile the new build has is the new one'
    Check (-not (Test-Path "$d\backend\rage")) 'a backend the new build dropped is gone'
    Check ((Text "$d\backend\unreal\UniversalHeadTracking.FSD-Win64-Shipping.ini") -eq 'settings') "a game's settings file is carried over"
    Check (-not (Test-Path "$d\backend\unreal\UniversalHeadTracking.FSD-Win64-Shipping.log")) 'a log is not carried over'
    Check ((Text "$d\headstart.exe") -eq 'app') 'files outside backend are left alone'
    Check (@(Leftovers $d).Count -eq 0) 'no backend.old or backend.remove.<n>'

    Write-Host 'an install that did not finish before, with a setting changed since'
    $d = Join-Path $work 'unfinished'
    Put "$d\backend.old\unreal\manifest.toml" 'old'
    Put "$d\backend.old\unreal\UniversalHeadTracking.FSD-Win64-Shipping.ini" 'settings'
    Put "$d\backend.old\unreal\UniversalHeadTracking.Abzu-Win64-Shipping.ini" 'old settings'
    Put "$d\backend\unreal\manifest.toml" 'partial'
    Put "$d\backend\unreal\profiles\Partial.toml" 'partial'
    Put "$d\backend\unreal\UniversalHeadTracking.Abzu-Win64-Shipping.ini" 'changed since'
    Check ((Install $d) -eq 0) 'exits 0'
    Check (-not (Test-Path "$d\backend\unreal\profiles\Partial.toml")) 'what the unfinished install copied is gone'
    Check ((Text "$d\backend\unreal\UniversalHeadTracking.FSD-Win64-Shipping.ini") -eq 'settings') 'the settings come from backend.old'
    Check ((Text "$d\backend\unreal\UniversalHeadTracking.Abzu-Win64-Shipping.ini") -eq 'changed since') 'a setting changed after the unfinished install is kept'
    Check (@(Leftovers $d).Count -eq 0) 'no backend.old or backend.remove.<n>'

    Write-Host 'an upgrade while a game has a backend DLL loaded and its log open'
    $d = Join-Path $work 'game'
    Put "$d\backend\unreal\manifest.toml" 'old'
    Put "$d\backend\unreal\UniversalHeadTracking.FSD-Win64-Shipping.ini" 'settings'
    Put "$d\webcam\a.onnx" 'old'
    Copy-Item $systemDll "$d\backend\unreal\Loaded.dll"
    $game = Start-Game "$d\backend\unreal\Loaded.dll" "$d\backend\unreal\UniversalHeadTracking.FSD-Win64-Shipping.log"
    try {
        Check ((Install $d) -eq 3) 'a silent install exits 3'
        Check (-not (Test-Path "$d\headstart-was-closed")) 'and stops before Headstart is closed'
        Check ((Text "$d\backend\unreal\manifest.toml") -eq 'old') 'backend is left as it was'
        Check (Test-Path "$d\webcam\a.onnx") 'and so is the webcam tracker'
        Check (@(Leftovers $d).Count -eq 0) 'no backend.old or backend.remove.<n>'
        Check ((Install $d 'PREUNINSTALL') -ne 0) 'the uninstaller stops before deleting anything'
        Check ((Text "$d\backend\unreal\manifest.toml") -eq 'old') 'backend is still as it was'
    } finally {
        Stop-Game $game
    }
    Check ((Install $d 'PREUNINSTALL') -eq 0) 'with the game closed the uninstaller goes on'
    Check ((Text "$d\backend\unreal\manifest.toml") -eq 'old') 'and its check leaves backend in place'

    Write-Host 'an upgrade while headstart-cli.exe is running'
    $d = Join-Path $work 'cli'
    Put "$d\backend\unreal\manifest.toml" 'old'
    Copy-Item (Join-Path $env:SystemRoot 'System32\ping.exe') "$d\headstart-cli.exe"
    $cli = Start-Process "$d\headstart-cli.exe" -ArgumentList '-n', '600', '127.0.0.1' -WindowStyle Hidden -PassThru
    $null = $cli.Handle
    try {
        Check ((Install $d) -eq 4) 'a silent install exits 4'
        Check (-not $cli.HasExited) 'with headstart-cli.exe still running'
        # Not Get-FileHash: started from PowerShell 7, as on the runners, Windows PowerShell can fail to find it.
        $same = [System.Linq.Enumerable]::SequenceEqual([byte[]][IO.File]::ReadAllBytes("$d\headstart-cli.exe"), [byte[]][IO.File]::ReadAllBytes((Join-Path $env:SystemRoot 'System32\ping.exe')))
        Check $same 'and unchanged'
        Check (-not (Test-Path "$d\headstart-was-closed")) 'and stops before Headstart is closed'
        Check ((Text "$d\backend\unreal\manifest.toml") -eq 'old') 'backend is left as it was'
        Check (@(Leftovers $d).Count -eq 0) 'no backend.uninstall-check, backend.old or backend.remove.<n>'
    } finally {
        Stop-Game $cli
    }
    Check ((Install $d) -eq 0) 'with headstart-cli.exe closed the install exits 0'
    Check ((Text "$d\backend\unreal\manifest.toml") -eq 'new') 'and backend is the new build'

    Write-Host 'Headstart updating itself with the installer window up'
    $d = Join-Path $work 'update'
    Put "$d\backend\unreal\manifest.toml" 'old'
    Put "$d\backend\unreal\UniversalHeadTracking.FSD-Win64-Shipping.ini" 'settings'
    Check ((Install-Update $d) -eq 0) 'exits 0 and closes its window'
    Check ((Text "$d\backend\unreal\manifest.toml") -eq 'new') 'backend is the new build'
    Check ((Text "$d\backend\unreal\UniversalHeadTracking.FSD-Win64-Shipping.ini") -eq 'settings') "a game's settings file is carried over"
    $d = Join-Path $work 'update-game'
    Put "$d\backend\unreal\manifest.toml" 'old'
    Copy-Item $systemDll "$d\backend\unreal\Loaded.dll"
    $game = Start-Game "$d\backend\unreal\Loaded.dll" "$d\backend\unreal\UniversalHeadTracking.FSD-Win64-Shipping.log"
    try {
        Check ((Install-Update $d) -eq 3) 'with a game holding backend it exits 3 without asking'
        Check (-not (Test-Path "$d\headstart-was-closed")) 'and stops before Headstart is closed'
        Check ((Install $d -update) -eq 3) 'started hidden (/S /UPDATE) it exits 3'
    } finally {
        Stop-Game $game
    }
    $d = Join-Path $work 'update-cli'
    Put "$d\backend\unreal\manifest.toml" 'old'
    Copy-Item (Join-Path $env:SystemRoot 'System32\ping.exe') "$d\headstart-cli.exe"
    $cli = Start-Process "$d\headstart-cli.exe" -ArgumentList '-n', '600', '127.0.0.1' -WindowStyle Hidden -PassThru
    $null = $cli.Handle
    try {
        Check ((Install-Update $d) -eq 4) 'with headstart-cli.exe running it exits 4 without asking'
        Check (-not (Test-Path "$d\headstart-was-closed")) 'and stops before Headstart is closed'
        Check ((Install $d -update) -eq 4) 'started hidden (/S /UPDATE) it exits 4'
    } finally {
        Stop-Game $cli
    }

    # Headstart waits on the installer it started, and Windows takes 35 seconds to close it.
    $app = Join-Path $work 'app.exe'
    Add-Type -OutputAssembly $app -OutputType WindowsApplication -TypeDefinition @'
public static class UpdatingHeadstart {
    public static void Main(string[] args) {
        var start = new System.Diagnostics.ProcessStartInfo(args[0], string.Join(" ", args, 1, args.Length - 1));
        start.UseShellExecute = false;
        System.Diagnostics.Process.Start(start).WaitForExit();
        System.IO.File.WriteAllText(System.Reflection.Assembly.GetEntryAssembly().Location + ".outlived", "");
    }
}
'@
    foreach ($case in @(
            @{ name = 'update-waiting'; from = ''; switches = '/S /UPDATE'; ended = $true; what = 'a Headstart updating itself is ended' }
            @{ name = 'update-elsewhere'; from = 'other\'; switches = '/S /UPDATE'; ended = $false; what = 'one run from another folder is not' }
            @{ name = 'no-update'; from = ''; switches = '/S'; ended = $false; what = 'one that runs an install that is no update is not' })) {
        $d = Join-Path $work $case.name
        Put "$d\backend\unreal\manifest.toml" 'old'
        $updating = "$d\$($case.from)headstart-hooks-test-not-running.exe"
        New-Item -ItemType Directory -Force (Split-Path -Parent $updating) | Out-Null
        Copy-Item $app $updating
        $h = Start-Process $updating -ArgumentList "`"$exe`" $($case.switches) /D=$d" -PassThru
        $null = $h.Handle
        if (-not $h.WaitForExit(30000)) { Stop-Game $h }
        $deadline = (Get-Date).AddSeconds(30)
        # The installer outlives the Headstart it ends. Nothing in $d is read while it runs: an open file there stops its moves.
        while ((Get-Process | Where-Object { $_.Path -eq $exe }) -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 100 }
        Check ((Text "$d\backend\unreal\manifest.toml") -eq 'new') 'the install goes in'
        Check ((Test-Path "$updating.outlived") -ne $case.ended) $case.what
    }

    # After Headstart is closed nothing waits on the installer: a failure there must stay on
    # screen for the player, not end the installer with no Headstart and nothing said.
    $d = Join-Path $work 'update-after-close'
    Put "$d\backend.uninstall-check\unreal\manifest.toml" 'checked'
    Copy-Item $systemDll "$d\backend.uninstall-check\unreal\Loaded.dll"
    $game = Start-Game "$d\backend.uninstall-check\unreal\Loaded.dll" "$d\backend.uninstall-check\unreal\UniversalHeadTracking.FSD-Win64-Shipping.log"
    try {
        Check ((Install-Update $d) -eq 'hung') 'a failure after Headstart is closed is left on screen'
        Check (Test-Path "$d\headstart-was-closed") 'and came after Headstart was closed'
    } finally {
        Stop-Game $game
    }

    Write-Host 'the installer run by hand'
    # Where a Headstart already installed is registered, for the test build of the installer.
    $registered = 'HKCU:\Software\headstart-hooks-test'
    New-Item -Path $registered -Force | Out-Null
    foreach ($v in '1.9.9', '2.0.4') {
        $d = Join-Path $work "by-hand-$v"
        Put "$d\backend\unreal\manifest.toml" 'old'
        Put "$d\backend\unreal\UniversalHeadTracking.FSD-Win64-Shipping.ini" 'settings'
        Put "$d\data\content\webcam-abc\a.onnx" 'downloaded'
        Set-ItemProperty -Path $registered -Name DisplayVersion -Value $v
        Check ((Install-ByHand $d) -eq 0) "over Headstart $v, older than itself, it exits 0 with no page shown"
        Check ("$(Text "$d\ran-with")" -match '^/P /UPDATE /R /BYHAND') 'and installs as an update does'
        Check ((Text "$d\backend\unreal\manifest.toml") -eq 'new') 'backend is the new build'
        Check ((Text "$d\backend\unreal\UniversalHeadTracking.FSD-Win64-Shipping.ini") -eq 'settings') "a game's settings file is carried over"
        Check ((Text "$d\data\content\webcam-abc\a.onnx") -eq 'downloaded') 'the webcam tracker is left alone'
    }
    foreach ($v in '2.0.5', '2.0.10', '3.0.0') {
        $d = Join-Path $work "by-hand-$v"
        New-Item -ItemType Directory $d | Out-Null
        Set-ItemProperty -Path $registered -Name DisplayVersion -Value $v
        Check ((Install-ByHand $d) -eq 'hung') "over Headstart $v, not older than itself, it shows its pages"
        Check ("$(Text "$d\ran-with")" -notmatch '/UPDATE') 'and is not an update'
    }
    $d = Join-Path $work 'by-hand-game'
    Put "$d\backend\unreal\manifest.toml" 'old'
    Set-ItemProperty -Path $registered -Name DisplayVersion -Value '1.9.9'
    Copy-Item $systemDll "$d\backend\unreal\Loaded.dll"
    $game = Start-Game "$d\backend\unreal\Loaded.dll" "$d\backend\unreal\UniversalHeadTracking.FSD-Win64-Shipping.log"
    try {
        Check ((Install-ByHand $d) -eq 'hung') 'with a game holding backend it asks, as no Headstart waits on it'
        Check (-not (Test-Path "$d\headstart-was-closed")) 'before Headstart is closed'
    } finally {
        Stop-Game $game
    }

    Write-Host 'an uninstall whose check left backend as backend.uninstall-check'
    $d = Join-Path $work 'stranded-uninstall'
    Put "$d\backend.uninstall-check\unreal\manifest.toml" 'old'
    Check ((Install $d 'PREUNINSTALL') -eq 0) 'the next uninstall goes on'
    Check ((Text "$d\backend\unreal\manifest.toml") -eq 'old') 'with backend moved back'
    Check (@(Leftovers $d).Count -eq 0) 'no backend.uninstall-check'
    $d = Join-Path $work 'stranded-install'
    Put "$d\backend.uninstall-check\unreal\manifest.toml" 'old'
    Put "$d\backend.uninstall-check\unreal\UniversalHeadTracking.FSD-Win64-Shipping.ini" 'settings'
    Check ((Install $d) -eq 0) 'the next install exits 0'
    Check ((Text "$d\backend\unreal\manifest.toml") -eq 'new') 'backend is the new build'
    Check ((Text "$d\backend\unreal\UniversalHeadTracking.FSD-Win64-Shipping.ini") -eq 'settings') "a game's settings file is carried over from it"
    Check (@(Leftovers $d).Count -eq 0) 'no backend.uninstall-check, backend.old or backend.remove.<n>'

    Write-Host 'a backend.uninstall-check beside a backend an older installer laid down after it'
    foreach ($hook in @('PREUNINSTALL', '')) {
        $d = Join-Path $work "stranded-beside-$hook"
        Put "$d\backend.uninstall-check\unreal\manifest.toml" 'checked'
        Put "$d\backend.uninstall-check\unreal\UniversalHeadTracking.FSD-Win64-Shipping.ini" 'settings'
        Put "$d\backend.uninstall-check\unreal\UniversalHeadTracking.Abzu-Win64-Shipping.ini" 'old settings'
        Put "$d\backend\unreal\manifest.toml" 'laid since'
        Put "$d\backend\unreal\UniversalHeadTracking.Abzu-Win64-Shipping.ini" 'changed since'
        Check ((Install $d $hook) -eq 0) "the $(if ($hook) { 'uninstaller' } else { 'installer' }) goes on"
        Check ((Text "$d\backend\unreal\UniversalHeadTracking.FSD-Win64-Shipping.ini") -eq 'settings') 'a settings file only the checked folder had is kept'
        Check ((Text "$d\backend\unreal\UniversalHeadTracking.Abzu-Win64-Shipping.ini") -eq 'changed since') 'a setting changed since is kept'
        Check (@(Leftovers $d).Count -eq 0) 'no backend.uninstall-check, backend.old or backend.remove.<n>'
    }

    Write-Host 'two upgrades while a process has a backend DLL loaded (no log open)'
    $d = Join-Path $work 'loaded'
    Put "$d\backend\unreal\manifest.toml" 'old'
    Put "$d\backend\unreal\profiles\Bodycam.toml" 'old'
    Copy-Item $systemDll "$d\backend\unreal\Loaded.dll"
    $game = Start-Game "$d\backend\unreal\Loaded.dll" ''
    try {
        Check ((Install $d) -eq 0) 'exits 0'
        Check (-not (Test-Path "$d\backend\unreal\profiles\Bodycam.toml")) 'the dropped profile is gone from backend'
        Check ((Text "$d\backend\unreal\manifest.toml") -eq 'new') 'backend is the new build'
        Check (Test-Path "$d\backend.remove.1\unreal\Loaded.dll") 'the loaded DLL waits in backend.remove.1'
        Check ((Install $d) -eq 0) 'a second install with the DLL still held exits 0'
        Check ((Text "$d\backend\unreal\manifest.toml") -eq 'new') 'backend is the new build again'
        Check ((@(Leftovers $d) -join ',') -eq 'backend.remove.1') 'only the held backend.remove.1 is left'
    } finally {
        Stop-Game $game
    }
    Put "$d\backend.old\unreal\manifest.toml" 'stray'
    Put "$d\backend\unreal\UniversalHeadTracking.FSD-Win64-Shipping.ini" 'settings'
    Put "$d\data\content\0.0.6-r1\content.json" 'downloaded'
    Check ((Install $d 'POSTUNINSTALL' -update) -eq 0) 'the uninstaller an update runs exits 0'
    Check (Test-Path "$d\data\content\0.0.6-r1\content.json") 'and leaves what Headstart downloaded'
    Put "$d\data\content\open.txt" 'open'
    $held = [IO.File]::Open("$d\data\content\open.txt", 'Open', 'Read', 'Read')
    try {
        Check ((Install $d 'POSTUNINSTALL') -eq 0) 'the uninstaller exits 0 while something holds what Headstart downloaded'
        Check (Test-Path "$d\data\content\0.0.6-r1\content.json") 'and leaves it whole'
    } finally {
        $held.Dispose()
    }
    Put "$d\backend.old\unreal\manifest.toml" 'stray'
    Put "$d\data\content.remove\a.onnx" 'stray'
    Check ((Install $d 'POSTUNINSTALL') -eq 0) 'the uninstaller exits 0'
    Check (@(Get-ChildItem "$d\data").Count -eq 0) 'the uninstaller deletes what Headstart downloaded'
    Check (@(Leftovers $d).Count -eq 0) 'the uninstaller deletes backend.old and backend.remove.<n>'
    Check ((Text "$d\backend\unreal\UniversalHeadTracking.FSD-Win64-Shipping.ini") -eq 'settings') 'the uninstaller leaves the settings files'

    Write-Host 'an uninstall with HeadStart Camera set up'
    $d = Join-Path $work 'camera'
    New-Item -ItemType Directory $d | Out-Null
    # A headstart-cli.exe that notes what it was run with, then deletes the camera's registration
    # and its files as the cli-deletes beside it says. Built with a plain name: the compiler Add-Type runs takes no letters outside its code page.
    $noter = Join-Path ([IO.Path]::GetTempPath()) "headstart-hooks-test-$([Guid]::NewGuid().ToString('N')).exe"
    Add-Type -OutputType ConsoleApplication -OutputAssembly $noter -TypeDefinition @'
public static class Noter {
    public static void Main(string[] args) {
        string dir = System.AppDomain.CurrentDomain.BaseDirectory;
        if (args[0] == "firewall-check") {
            System.Console.WriteLine(System.IO.File.Exists(System.IO.Path.Combine(dir, "firewall-rule")) ? "rule" : "no rule");
            return;
        }
        if (args[0] == "plugin-remove") {
            System.IO.File.AppendAllText(System.IO.Path.Combine(dir, "plugins-removed"), "x");
            string kept = System.IO.Path.Combine(dir, "cli-kept");
            if (System.IO.File.Exists(kept)) System.Console.WriteLine("kept " + System.IO.File.ReadAllText(kept));
            return;
        }
        System.IO.File.AppendAllText(System.IO.Path.Combine(dir, "cli-ran-with"), string.Join(" ", args));
        string deletes = System.IO.Path.Combine(dir, "cli-deletes");
        if (!System.IO.File.Exists(deletes)) return;
        string what = System.IO.File.ReadAllText(deletes);
        if (what.Contains("registration")) Microsoft.Win32.Registry.CurrentUser.DeleteSubKeyTree(@"Software\Classes\CLSID\{0F3B7C1E-5A0D-4C55-9D0B-6E1B7A2F4C11}");
        if (what.Contains("files")) System.IO.Directory.Delete(System.IO.Path.Combine(dir, "camera"), true);
    }
}
'@
    try { Copy-Item -LiteralPath $noter "$d\headstart-cli.exe" } finally { Remove-Item -LiteralPath $noter }
    Check ((Install $d 'PREUNINSTALL') -eq 0) 'with no camera the uninstaller exits 0'
    Check ((Text "$d\cli-ran-with") -eq $null) 'and asks for no administrator'
    Check ((Text "$d\plugins-removed") -eq 'x') 'and has headstart-cli take the plugin out of the games'
    Put "$d\camera\1-1\HeadstartCamera.dll" 'dll'
    Check ((Install $d 'PREUNINSTALL' -update) -eq 0) 'the uninstaller an update runs exits 0'
    Check ((Text "$d\cli-ran-with") -eq $null) 'and leaves the camera'
    Check ((Text "$d\plugins-removed") -eq 'x') 'and leaves the plugins to the new HeadStart'
    Check ((Install $d 'PREUNINSTALL') -eq 0) 'the uninstaller exits 0'
    Check ((Text "$d\cli-ran-with") -eq 'camera-remove') 'and has headstart-cli take the camera out'

    Remove-Item -LiteralPath "$d\cli-ran-with"
    Put "$d\firewall-rule" 'there'
    Check ((Install $d 'PREUNINSTALL' -update) -eq 0) 'with a firewall rule the uninstaller an update runs exits 0'
    Check ((Text "$d\cli-ran-with") -eq $null) 'and leaves the rule'
    Check ((Install $d 'PREUNINSTALL') -eq 0) 'with a firewall rule and the camera the uninstaller exits 0'
    Check ((Text "$d\cli-ran-with") -eq 'camera-remove --firewall') 'and asks for an administrator once for both'
    Remove-Item -LiteralPath "$d\cli-ran-with"
    Remove-Item -LiteralPath "$d\camera" -Recurse
    Remove-Item -LiteralPath "$d\headstart-was-closed" -ErrorAction SilentlyContinue
    Check ((Install $d 'PREUNINSTALL') -eq 0) 'with a firewall rule alone the uninstaller exits 0'
    Check ((Text "$d\cli-ran-with") -eq 'firewall-remove') 'and has headstart-cli take the rule out'
    Check (Test-Path "$d\headstart-was-closed") 'having closed Headstart first'
    Remove-Item -LiteralPath "$d\firewall-rule"

    # The message box waits for a click, so the run that shows it counts as 'hung'.
    function Uninstall-Camera([string]$deletes, [string]$options = '/P', [switch]$unregistered, [string]$class = '{0F3B7C1E-5A0D-4C55-9D0B-6E1B7A2F4C11}') {
        Put "$d\camera\1-1\HeadstartCamera.dll" 'dll'
        Put "$d\cli-deletes" $deletes
        Remove-Item -LiteralPath 'HKCU:\Software\Classes\CLSID\{0F3B7C1E-5A0D-4C55-9D0B-6E1B7A2F4C11}' -Recurse -ErrorAction SilentlyContinue
        Remove-Item -LiteralPath 'HKCU:\Software\Classes\CLSID\{0F3B7C1E-5A0D-4C55-9D0B-6E1B7A2F4C12}' -Recurse -ErrorAction SilentlyContinue
        if (-not $unregistered) {
            New-Item -Force "HKCU:\Software\Classes\CLSID\$class\InprocServer32" -Value 'a.dll' | Out-Null
        }
        $code = [HooksTestDesktop]::Run($passiveExe, "$options /HOOK=UNINSTALL /D=$d", 15000)
        if ($code -eq -1) { return 'hung' }
        return [int]$code
    }
    Check ((Uninstall-Camera 'registration') -eq 'hung') 'with the DLL still open in Windows it says to restart'
    $strings = [IO.File]::ReadAllLines((Join-Path $repo 'src-tauri\installer-strings.nsh')) | Where-Object { $_ -match '^LangString headstart_camera_at_restart \d+ "(.*)"$' } | ForEach-Object { $Matches[1].Replace('$HeadstartWhere', "$d\camera") }
    Check ($strings -contains [HooksTestDesktop]::Said.Trim()) 'and names the folder'
    Check (Test-Path "$d\headstart-was-closed") 'having closed Headstart first'
    Check ((Uninstall-Camera 'registration' '/S') -eq 0) 'and a silent uninstall does not stop to say it'
    Check ((Uninstall-Camera 'registration files') -eq 0) 'with the camera gone it says nothing'
    Check ((Uninstall-Camera '') -eq 0) 'nor with the camera left registered, which a restart does not remove'
    Check ((Uninstall-Camera '' -class '{0F3B7C1E-5A0D-4C55-9D0B-6E1B7A2F4C12}') -eq 0) 'nor with the one an earlier HeadStart registered left'
    Put "$d\cli-kept" 'C:\Games\ETS2\plugins\p.dll'
    Check ((Uninstall-Camera 'registration files') -eq 'hung') 'with the plugin still in a game it says so'
    $strings = [IO.File]::ReadAllLines((Join-Path $repo 'src-tauri\installer-strings.nsh')) | Where-Object { $_ -match '^LangString headstart_plugin_left \d+ "(.*)"$' } | ForEach-Object { $Matches[1].Replace('$HeadstartWhere', 'C:\Games\ETS2\plugins\p.dll') }
    Check ($strings -contains [HooksTestDesktop]::Said.Trim()) 'and names the file'
    Check ((Uninstall-Camera 'registration files' '/S') -eq 0) 'and a silent uninstall does not stop to say it'
    Remove-Item -LiteralPath "$d\cli-kept"
    Remove-Item -LiteralPath "$d\headstart-cli.exe"
    Check ((Uninstall-Camera '') -eq 0) 'nor with the administrator prompt refused'
    Check ((Uninstall-Camera '' -unregistered) -eq 0) 'nor with it refused over files that were never registered'
} finally {
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath 'HKCU:\Software\headstart-hooks-test' -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath 'HKCU:\Software\Classes\CLSID\{0F3B7C1E-5A0D-4C55-9D0B-6E1B7A2F4C11}' -Recurse -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath 'HKCU:\Software\Classes\CLSID\{0F3B7C1E-5A0D-4C55-9D0B-6E1B7A2F4C12}' -Recurse -ErrorAction SilentlyContinue
    $turn.ReleaseMutex()
}

if ($failures.Count -gt 0) {
    throw "$($failures.Count) installer hook check(s) failed: $($failures -join '; ')"
}
Write-Host 'installer hooks: all checks passed'
