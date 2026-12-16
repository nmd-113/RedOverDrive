param([Parameter(Mandatory)][string]$Application, [Parameter(Mandatory)][string]$Output,
      [string]$Scenario = '*', [switch]$PixelTests, [switch]$SettingsEvents, [switch]$MultiGpuTests,
      [switch]$ShaderCacheTests, [switch]$LauncherRestoreTests)
$ErrorActionPreference = 'Stop'
$root = (New-Item -ItemType Directory -Force (Join-Path $Output ([guid]::NewGuid().ToString('N')))).FullName
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class UiCheck {
    delegate bool ChildCallback(IntPtr window, IntPtr parameter);
    [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr parent, ChildCallback callback, IntPtr parameter);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr window, StringBuilder name, int maximum);
    [DllImport("user32.dll", EntryPoint = "SendMessageW", CharSet = CharSet.Unicode)] static extern IntPtr GetText(IntPtr window, uint message, IntPtr length, StringBuilder result);
    [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr window, uint message, IntPtr wparam, IntPtr lparam);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr window, uint message, IntPtr wparam, IntPtr lparam);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr window);
    [DllImport("user32.dll",CharSet = CharSet.Unicode)] public static extern IntPtr FindWindow(string cls, string name);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr window, out uint pid);
    [DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr window, uint command);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr window, int id);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr window, out Rect bounds);
    [DllImport("user32.dll")] public static extern bool GetCursorPos(out Point point);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(Point point);
    [DllImport("user32.dll")] public static extern void mouse_event(uint flags,uint x,uint y,uint data,IntPtr extra);
    [StructLayout(LayoutKind.Sequential)] public struct Point { public int X,Y; }
    [StructLayout(LayoutKind.Sequential)] public struct Rect { public int Left,Top,Right,Bottom; }
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr window);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr window);
    public static IntPtr Button(IntPtr parent, string caption) { return Button(parent, caption, false); }
    public static IntPtr Button(IntPtr parent, string caption, bool includeDisabled) {
        IntPtr found = IntPtr.Zero;
        EnumChildWindows(parent, (window, _) => {
            if (!IsWindowVisible(window) || (!includeDisabled && !IsWindowEnabled(window))) return true;
            var name = new StringBuilder(32);
            GetClassName(window, name, name.Capacity);
            if (name.ToString() != "Button") return true;
            var text = new StringBuilder(256);
            GetText(window, 0xD, (IntPtr)text.Capacity, text);
            if (text.ToString() != caption) return true;
            found = window;
            return false;
        }, IntPtr.Zero);
        return found;
    }
}
'@
function Button([string]$name) {
    $button = WaitForButton $name
    $null = [UiCheck]::SendMessage($button, 0xF5, [IntPtr]::Zero, [IntPtr]::Zero)
}
function WaitForButton([string]$name) {
    $wait = [Diagnostics.Stopwatch]::StartNew()
    do {
        $button = [UiCheck]::Button($main, $name)
        if ($button -ne [IntPtr]::Zero) { return $button }
        Start-Sleep -Milliseconds 40
    } while ($wait.ElapsedMilliseconds -lt 4000)
    throw "Expected button: $name"
}

if ($ShaderCacheTests) {
    if ([IO.Path]::GetFileName($Application) -ne 'RedOverDriveSimulated.exe') {
        throw 'Reset Shader Cache tests require the simulated-driver executable'
    }

    function FindShaderDialog {
        $dialog = [UiCheck]::FindWindow('#32770', 'Reset Shader Cache')
        if ($dialog -eq [IntPtr]::Zero -or [UiCheck]::GetWindow($dialog, 4) -ne $main) { return [IntPtr]::Zero }
        [uint32]$owner = 0
        $null = [UiCheck]::GetWindowThreadProcessId($dialog, [ref]$owner)
        if ($owner -ne $p.Id) { return [IntPtr]::Zero }
        return $dialog
    }

    function WaitForShaderDialog {
        $wait = [Diagnostics.Stopwatch]::StartNew()
        do {
            $dialog = FindShaderDialog
            if ($dialog -ne [IntPtr]::Zero) { return $dialog }
            Start-Sleep -Milliseconds 40
        } while ($wait.ElapsedMilliseconds -lt 4000)
        throw 'The shader cache confirmation did not open'
    }

    function AnswerShaderDialog([IntPtr]$dialog, [int]$answer) {
        $control = [UiCheck]::GetDlgItem($dialog, $answer)
        if ($control -eq [IntPtr]::Zero -or ![UiCheck]::PostMessage($dialog, 0x111, [IntPtr]$answer, $control)) {
            throw 'Could not answer the shader cache confirmation'
        }
        $wait = [Diagnostics.Stopwatch]::StartNew()
        while ((FindShaderDialog) -ne [IntPtr]::Zero -and $wait.ElapsedMilliseconds -lt 4000) {
            Start-Sleep -Milliseconds 40
        }
        if ((FindShaderDialog) -ne [IntPtr]::Zero) { throw 'The shader cache confirmation did not close' }
    }

    foreach ($supported in @($true, $false)) {
        $folder = Join-Path $root "shader-cache-$supported"
        $data = (New-Item -ItemType Directory -Force (Join-Path $folder 'Data')).FullName
        $app = Join-Path $folder 'RedOverDrive.exe'
        $trace = Join-Path $data 'shader-cache-reset.txt'
        $capability = Join-Path $data 'shader-cache-supported'
        Copy-Item -LiteralPath $Application -Destination $app
        [IO.File]::WriteAllLines((Join-Path $data 'preferences.atdata'), @('AT-PREFS-2','1500 0 0 0 0 3'), [Text.Encoding]::Unicode)
        if ($supported) { New-Item -ItemType File -Path $capability | Out-Null }
        $p = Start-Process -FilePath $app -ArgumentList '--portable' -PassThru
        $main = [IntPtr]::Zero
        try {
            $wait = [Diagnostics.Stopwatch]::StartNew()
            do {
                Start-Sleep -Milliseconds 50
                $p.Refresh()
                $main = $p.MainWindowHandle
            } while ($main -eq [IntPtr]::Zero -and !$p.HasExited -and $wait.ElapsedMilliseconds -lt 6000)
            if ($main -eq [IntPtr]::Zero) { throw 'No window for the shader cache fixture' }
            Button 'Global Graphics'
            $null = WaitForButton 'Refresh'
            Button 'Advanced Settings'
            if ($supported) {
                $button = WaitForButton 'Reset Shader Cache'
                $null = [UiCheck]::PostMessage($button, 0xF5, [IntPtr]::Zero, [IntPtr]::Zero)
                $dialog = WaitForShaderDialog
                $default = [UiCheck]::SendMessage($dialog, 0x400, [IntPtr]::Zero, [IntPtr]::Zero).ToInt64()
                if (($default -band 0xffff) -ne 7 -or (Test-Path -LiteralPath $trace)) {
                    throw 'Confirmation should default to No and wait before calling the driver'
                }
                AnswerShaderDialog $dialog 7
                $button = WaitForButton 'Reset Shader Cache'
                if (Test-Path -LiteralPath $trace) { throw 'Cancelling triggered a reset' }

                $null = [UiCheck]::PostMessage($button, 0xF5, [IntPtr]::Zero, [IntPtr]::Zero)
                $dialog = WaitForShaderDialog
                Remove-Item -LiteralPath $capability
                AnswerShaderDialog $dialog 6
                $wait.Restart()
                do {
                    $disabled = [UiCheck]::Button($main, 'Reset Shader Cache', $true)
                    if ($disabled -ne [IntPtr]::Zero -and ![UiCheck]::IsWindowEnabled($disabled) -and
                        [UiCheck]::Button($main, 'Refresh') -ne [IntPtr]::Zero) { break }
                    Start-Sleep -Milliseconds 40
                } while ($wait.ElapsedMilliseconds -lt 4000)
                if ($wait.ElapsedMilliseconds -ge 4000 -or (Test-Path -LiteralPath $trace)) {
                    throw 'Reset passed through after the simulated driver withdrew support'
                }
                New-Item -ItemType File -Path $capability | Out-Null
                Button 'Refresh'
                $button = WaitForButton 'Reset Shader Cache'
                $null = [UiCheck]::PostMessage($button, 0xF5, [IntPtr]::Zero, [IntPtr]::Zero)
                $dialog = WaitForShaderDialog
                if (Test-Path -LiteralPath $trace) { throw 'A reset ran before approval' }
                AnswerShaderDialog $dialog 6
                $wait.Restart()
                while (!(Test-Path -LiteralPath $trace) -and $wait.ElapsedMilliseconds -lt 4000) {
                    Start-Sleep -Milliseconds 40
                }
                $null = WaitForButton 'Reset Shader Cache'
                if (!(Test-Path -LiteralPath $trace) -or [IO.File]::ReadAllText($trace).Trim() -ne 'reset') {
                    throw 'Approving the reset should submit exactly one request'
                }
            } else {
                $button = [UiCheck]::Button($main, 'Reset Shader Cache', $true)
                if ($button -eq [IntPtr]::Zero -or [UiCheck]::IsWindowEnabled($button) -or
                    (Test-Path -LiteralPath $trace)) { throw 'The unavailable reset should be visible and disabled' }
            }
        } finally {
            if (!$p.HasExited -and $main -ne [IntPtr]::Zero) {
                $dialog = FindShaderDialog
                if ($dialog -ne [IntPtr]::Zero) { AnswerShaderDialog $dialog 7 }
                $null = [UiCheck]::PostMessage($main, 0x10, [IntPtr]::Zero, [IntPtr]::Zero)
                if (!$p.WaitForExit(6000)) { Stop-Process -Id $p.Id }
            }
        }
    }
    'PASS simulated shader cache support, confirmation, cancellation, stale support rejection, and reset'
    return
}

function ChooseMenuItem([string]$caption, [int]$index, [int]$count) {
    $button = WaitForButton $caption
    $cursor = New-Object UiCheck+Point
    $null = [UiCheck]::GetCursorPos([ref]$cursor)
    try {
        $null = [UiCheck]::SetForegroundWindow($main)
        $null = [UiCheck]::PostMessage($button, 0xF5, [IntPtr]::Zero, [IntPtr]::Zero)
        $wait = [Diagnostics.Stopwatch]::StartNew()
        do {
            $popup = [UiCheck]::FindWindow('#32768', $null)
            [uint32]$owner = 0
            if ($popup -ne [IntPtr]::Zero) {
                $null = [UiCheck]::GetWindowThreadProcessId($popup, [ref]$owner)
                if ($owner -eq $p.Id) { break }
            }
            Start-Sleep -Milliseconds 50
        } while ($wait.ElapsedMilliseconds -lt 4000)
        if ($owner -ne $p.Id) { throw "Fixture menu for $caption did not open" }
        $bounds = New-Object UiCheck+Rect
        if (![UiCheck]::GetWindowRect($popup, [ref]$bounds)) { throw 'Fixture menu has no bounds' }
        $choice = New-Object UiCheck+Point
        $choice.X = ($bounds.Left + $bounds.Right) / 2
        $choice.Y = $bounds.Top + ($bounds.Bottom - $bounds.Top) * ($index + 0.5) / $count
        if ([UiCheck]::WindowFromPoint($choice) -ne $popup) { throw 'Fixture menu item is obscured' }
        $null = [UiCheck]::SetCursorPos($choice.X, $choice.Y)
        Start-Sleep -Milliseconds 75
        if ([UiCheck]::WindowFromPoint($choice) -ne $popup) { throw 'Fixture menu closed before the click' }
        [UiCheck]::mouse_event(2, 0, 0, 0, [IntPtr]::Zero)
        Start-Sleep -Milliseconds 30
        [UiCheck]::mouse_event(4, 0, 0, 0, [IntPtr]::Zero)
        $wait.Restart()
        while ([UiCheck]::WindowFromPoint($choice) -eq $popup -and $wait.ElapsedMilliseconds -lt 1000) {
            Start-Sleep -Milliseconds 30
        }
    } finally {
        $null = [UiCheck]::SetCursorPos($cursor.X, $cursor.Y)
    }
}
$fixture = Join-Path $root 'TestGame.exe'
if (!(Test-Path -LiteralPath $fixture)) { Add-Type -OutputAssembly $fixture -OutputType WindowsApplication -TypeDefinition @'
using System;
using System.IO;
public static class TestGame {
    public static void Main(string[] args) {
        string data = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "Data");
        string writes = Path.Combine(data, "writes.txt");
        File.WriteAllText(Path.Combine(data, "launched.txt"),
            (File.Exists(writes) ? File.ReadAllText(writes) : "") + "arguments " + String.Join(" ", args));
    }
}
'@
}
function Quote-Field([string]$text) { '"' + $text.Replace('\','\\').Replace('"','\"') + '"' }
if ($LauncherRestoreTests) {
    if ([IO.Path]::GetFileName($Application) -ne 'RedOverDriveSimulated.exe') {
        throw 'Launcher restore tests require the simulated-driver executable'
    }
    $launcherFixture = Join-Path $root 'TestLauncher.exe'
    Add-Type -OutputAssembly $launcherFixture -OutputType WindowsApplication -TypeDefinition @'
using System;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Threading;

public static class LauncherFixture {
    private static bool WaitForFile(string path) {
        Stopwatch timeout = Stopwatch.StartNew();
        while (!File.Exists(path) && timeout.ElapsedMilliseconds < 25000) Thread.Sleep(20);
        return File.Exists(path);
    }
    private static string Quote(string text) { return "\"" + text + "\""; }
    public static void Main(string[] args) {
        if (args.Length == 3 && args[0] == "game") {
            File.WriteAllText(args[1], Process.GetCurrentProcess().Id.ToString(CultureInfo.InvariantCulture));
            WaitForFile(args[2]);
            return;
        }
        if (args.Length != 1) return;
        string data = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "Data");
        string actualGame = File.ReadAllText(Path.Combine(data, "real-exe.txt"));
        File.WriteAllText(Path.Combine(data, "launch-uri.txt"), args[0]);
        File.WriteAllText(Path.Combine(data, "launcher-pid.txt"), Process.GetCurrentProcess().Id.ToString(CultureInfo.InvariantCulture));
        if (WaitForFile(Path.Combine(data, "start-game"))) {
            using (Process child = Process.Start(new ProcessStartInfo(actualGame,
                "game " + Quote(Path.Combine(data, "real-started")) + " " + Quote(Path.Combine(data, "exit-game"))) {
                UseShellExecute = false
            })) {
                WaitForFile(Path.Combine(data, "exit-launcher"));
            }
        }
    }
}
'@
    function WaitForFixture([scriptblock]$ready, [string]$message, [int]$timeout = 7000) {
        $wait = [Diagnostics.Stopwatch]::StartNew()
        do {
            if (& $ready) { return }
            Start-Sleep -Milliseconds 50
        } while ($wait.ElapsedMilliseconds -lt $timeout)
        throw $message
    }
    function LauncherRestore([bool]$steam) {
        $name = if ($steam) { 'steam' } else { 'epic' }
        if ($name -notlike $Scenario) { return }
        $folder = (New-Item -ItemType Directory -Path (Join-Path $root $name)).FullName
        $data = (New-Item -ItemType Directory -Path (Join-Path $folder 'Data')).FullName
        $gameFolder = (New-Item -ItemType Directory -Path (Join-Path $folder 'Installed Game')).FullName
        $decoyFolder = (New-Item -ItemType Directory -Path (Join-Path $folder 'Unrelated Game')).FullName
        $app = Join-Path $folder 'RedOverDrive.exe'
        $game = Join-Path $gameFolder 'Game.exe'
        $decoy = Join-Path $decoyFolder 'Game.exe'
        $trace = Join-Path $data 'writes.txt'
        $library = Join-Path $data 'games.atdata'
        Copy-Item -LiteralPath $Application -Destination $app
        Copy-Item -LiteralPath $launcherFixture -Destination (Join-Path $folder 'TestLauncher.exe')
        Copy-Item -LiteralPath $launcherFixture -Destination $game
        Copy-Item -LiteralPath $launcherFixture -Destination $decoy
        [IO.File]::WriteAllText((Join-Path $data 'real-exe.txt'), $game)
        [IO.File]::WriteAllLines((Join-Path $data 'preferences.atdata'), @('AT-PREFS-2','1500 0 0 0 0 3'), [Text.Encoding]::Unicode)
        $preset = '"" "" 1 "fixture-model" "Fixture GPU" 1 aa-mode 1 1'
        $row = if ($steam) {
            '1 0 "Test game" "123456789" ' + $preset + ' 0 "" ' + (Quote-Field $game)
        } else {
            '0 0 "Test game" ' + (Quote-Field $game) + ' ' + $preset + ' 1 "namespace:item:game" ""'
        }
        [IO.File]::WriteAllLines($library, @('AT-GAMES-6','1',$row), [Text.Encoding]::Unicode)
        $prior = $decoyProcess = $launcher = $null
        $script:main = [IntPtr]::Zero
        $script:p = Start-Process -FilePath $app -ArgumentList '--portable' -PassThru
        try {
            WaitForFixture {
                $p.Refresh()
                $script:main = $p.MainWindowHandle
                $main -ne [IntPtr]::Zero
            } "No window for $name"
            if ($steam) {
                $priorStarted = Join-Path $data 'prior-started'
                $priorExit = Join-Path $data 'exit-prior'
                $prior = Start-Process -FilePath $game -ArgumentList ('game "{0}" "{1}"' -f $priorStarted, $priorExit) -PassThru
                WaitForFixture { Test-Path -LiteralPath $priorStarted } 'Pre-existing game process did not start'
            }
            Button 'Launch'
            WaitForFixture {
                (Test-Path -LiteralPath (Join-Path $data 'launcher-pid.txt')) -and
                (Test-Path -LiteralPath (Join-Path $data 'launch-uri.txt'))
            } "$name did not hand off to the launcher"
            $launchPid = [int][IO.File]::ReadAllText((Join-Path $data 'launcher-pid.txt'))
            $launcher = Get-Process -Id $launchPid
            $expectedUri = if ($steam) { 'steam://rungameid/123456789' } else { 'com.epicgames.launcher://apps/namespace%3Aitem%3Agame?action=launch&silent=true' }
            if ([IO.File]::ReadAllText((Join-Path $data 'launch-uri.txt')) -cne $expectedUri) {
                throw "$name used an unexpected launch URI"
            }
            if ([IO.File]::ReadAllText($trace) -replace '\r?\n','|' -ne 'aa-mode 1|') {
                throw "$name must apply its preset before launcher handoff"
            }
            if ($steam) {
                $decoyStarted = Join-Path $data 'decoy-started'
                $decoyExit = Join-Path $data 'exit-decoy'
                $decoyProcess = Start-Process -FilePath $decoy -ArgumentList ('game "{0}" "{1}"' -f $decoyStarted, $decoyExit) -PassThru
                WaitForFixture { Test-Path -LiteralPath $decoyStarted } 'Same-name process did not start'
                Start-Sleep -Milliseconds 1600
                [IO.File]::WriteAllText($priorExit, '')
                [IO.File]::WriteAllText($decoyExit, '')
                if (!$prior.WaitForExit(3000) -or !$decoyProcess.WaitForExit(3000)) { throw 'Fixture noise processes did not exit' }
                Start-Sleep -Milliseconds 3400
                if ([IO.File]::ReadAllText($trace) -replace '\r?\n','|' -ne 'aa-mode 1|') {
                    throw "$name restored after an unrelated or previously running process exited"
                }
            }
            [IO.File]::WriteAllText((Join-Path $data 'start-game'), '')
            WaitForFixture { Test-Path -LiteralPath (Join-Path $data 'real-started') } "No real game process for $name"
            Start-Sleep -Milliseconds 1600
            if ([IO.File]::ReadAllText($trace) -replace '\r?\n','|' -ne 'aa-mode 1|') {
                throw "$name restored while the game was running"
            }
            [IO.File]::WriteAllText((Join-Path $data 'exit-game'), '')
            WaitForFixture {
                ([IO.File]::ReadAllText($trace) -replace '\r?\n','|') -eq 'aa-mode 1|aa-mode 0|'
            } "$name graphics were not restored after the real game process exited"
            if ($launcher.HasExited -or $p.HasExited) { throw "$name restoration happened after a launcher or app exit" }
            "PASS $name restores after the exact game executable exits with the launcher still open"
        } finally {
            foreach ($gate in @('exit-game','exit-launcher','exit-prior','exit-decoy')) {
                [IO.File]::WriteAllText((Join-Path $data $gate), '')
            }
            if (!$p.HasExited) {
                $keep = [UiCheck]::Button($main, 'Keep Current Graphics')
                if ($keep -ne [IntPtr]::Zero) {
                    $null = [UiCheck]::SendMessage($keep, 0xF5, [IntPtr]::Zero, [IntPtr]::Zero)
                }
                $null = [UiCheck]::PostMessage($main,0x10,[IntPtr]::Zero,[IntPtr]::Zero)
                if (!$p.WaitForExit(6000)) { Stop-Process -Id $p.Id }
            }
            foreach ($process in @($prior,$decoyProcess,$launcher)) {
                if ($process -and !$process.HasExited -and !$process.WaitForExit(3000)) { Stop-Process -Id $process.Id }
            }
        }
    }
    LauncherRestore $true
    LauncherRestore $false
    return
}
function Smoke($name, $preset, [bool]$profileButton, $expectedTrace, [bool]$mustLaunch,
               [switch]$MissingExecutableAtLaunch, [switch]$RestoreAtExit, [switch]$Gog) {
    if ($PixelTests -or $SettingsEvents -or $MultiGpuTests -or $ShaderCacheTests -or $name -notlike $Scenario) { return }
    $folder = Join-Path $root ($name + '-' + $PID)
    $data = (New-Item -ItemType Directory -Force (Join-Path $folder 'Data')).FullName
    $app = Join-Path $folder 'RedOverDrive.exe'
    $game = Join-Path $folder 'TestGame.exe'
    Copy-Item -LiteralPath $Application -Destination $app
    Copy-Item -LiteralPath $fixture -Destination $game
    if ($MissingExecutableAtLaunch) {
        $null = New-Item -ItemType File -Path (Join-Path $data 'remove-game-before-launch')
    }
    $library = Join-Path $data 'games.atdata'
    $launch = Join-Path $data 'launched.txt'
    $trace = Join-Path $data 'writes.txt'
    [IO.File]::WriteAllLines((Join-Path $data 'preferences.atdata'), @('AT-PREFS-2','1500 0 0 0 0 3'), [Text.Encoding]::Unicode)
    $entry = '0 0 "Test game" ' + (Quote-Field $game) + ' "" "fixture arguments" ' + $preset
    if ($RestoreAtExit) { $entry += ' 1' }
    $header = if ($RestoreAtExit) { 'AT-GAMES-4' } else { 'AT-GAMES-3' }
    if ($Gog) {
        if (!$RestoreAtExit) { $entry += ' 0' }
        $header = 'AT-GAMES-5'
        $entry += ' 2 "1234567890"'
    }
    [IO.File]::WriteAllLines($library, @($header,'1',$entry), [Text.Encoding]::Unicode)
    $script:p = Start-Process -FilePath $app -ArgumentList '--portable' -PassThru
    $script:main = [IntPtr]::Zero
    try {
        $wait = [Diagnostics.Stopwatch]::StartNew()
        while ($main -eq [IntPtr]::Zero -and $wait.ElapsedMilliseconds -lt 6000) {
            Start-Sleep -Milliseconds 50
            $p.Refresh()
            $script:main = $p.MainWindowHandle
        }
        if ($main -eq [IntPtr]::Zero) { throw "No window for $name" }
        Start-Sleep -Milliseconds 330
        if ($profileButton -or $RestoreAtExit) { Button 'Profile' }
        if ($RestoreAtExit) {
            # Exercise the actual editor before testing restoration on exit.
            Button 'Game Details'
            Button 'Restore graphics on exit enabled'
            $null = WaitForButton 'Restore graphics on exit disabled'
            Button 'Restore graphics on exit disabled'
            $null = WaitForButton 'Restore graphics on exit enabled'
            if ([UiCheck]::Button($main, 'Save Profile') -ne [IntPtr]::Zero) {
                throw "$name should clear the draft after changing back to the saved value"
            }
            Button 'Restore graphics on exit enabled'
            Button 'Save Profile'
            if ([IO.File]::ReadAllLines($library)[-1] -notmatch ' aa-mode 1( 0 2 "[0-9]+")?$') {
                throw "$name did not save restore-on-exit disabled"
            }
            Button 'Restore graphics on exit disabled'
            Button 'Save Profile'
            if ([IO.File]::ReadAllLines($library)[-1] -notmatch ' aa-mode 1 1( 2 "[0-9]+")?$') {
                throw "$name did not save restore-on-exit enabled"
            }
            Button 'Game Library'
        }
        Button 'Launch'
        if ($mustLaunch) {
            $wait.Restart()
            while (!(Test-Path -LiteralPath $launch) -and $wait.ElapsedMilliseconds -lt 4000) {
                Start-Sleep -Milliseconds 50
            }
            if (!(Test-Path -LiteralPath $launch)) { throw "$name did not launch" }
            $observed = ([IO.File]::ReadAllText($launch) -replace '\r?\n','|')
            if ($observed -ne ($expectedTrace + 'arguments fixture arguments')) { throw "$name launch observed $observed" }
            if ([IO.File]::ReadAllText($library) -notmatch '0 [1-9][0-9]+ "Test game"') { throw "$name lacks launch history" }
        } else {
            Start-Sleep -Milliseconds 600
            if (Test-Path -LiteralPath $launch) { throw "$name launched despite failure" }
            if ([IO.File]::ReadAllText($library) -notmatch '0 0 "Test game"') { throw "$name recorded a blocked launch" }
        }
        $finalTrace = if ($RestoreAtExit) { $expectedTrace + 'aa-mode 0|' } else { $expectedTrace }
        $wait.Restart()
        do {
            $writes = if (Test-Path -LiteralPath $trace) { ([IO.File]::ReadAllText($trace) -replace '\r?\n','|') } else { '' }
            if ($writes -eq $finalTrace) { break }
            Start-Sleep -Milliseconds 50
        } while ($wait.ElapsedMilliseconds -lt 4000)
        if ($writes -ne $finalTrace) { throw "$name unexpected writes $writes" }
        "PASS $name"
    } finally {
        if (!$p.HasExited) {
            $keep = [UiCheck]::Button($main, 'Keep Current Graphics')
            if ($keep -ne [IntPtr]::Zero) {
                $null = [UiCheck]::SendMessage($keep, 0xF5, [IntPtr]::Zero, [IntPtr]::Zero)
            }
            $null = [UiCheck]::PostMessage($main,0x10,[IntPtr]::Zero,[IntPtr]::Zero)
            if (!$p.WaitForExit(6000)) { Stop-Process -Id $p.Id }
        }
    }
}
Smoke 'library-parent-and-child' '1 "fixture-model" "Fixture GPU" 2 aa-mode 1 aa-level 3' $false 'aa-mode 1|aa-level 3|' $true
Smoke 'profile-parent-and-child' '1 "fixture-model" "Fixture GPU" 2 aa-mode 1 aa-level 2' $true 'aa-mode 1|aa-level 2|' $true
Smoke 'no-preset' '0' $false '' $true
Smoke 'dormant-setting' '1 "fixture-model" "Fixture GPU" 2 aa-mode 0 aa-level 3' $false '' $true
Smoke 'missing-parent' '1 "fixture-model" "Fixture GPU" 1 aa-level 3' $false '' $false
Smoke 'matching-setting' '1 "fixture-model" "Fixture GPU" 1 aa-mode 0' $false '' $true
Smoke 'invalid-setting' '1 "fixture-model" "Fixture GPU" 2 aa-mode 1 aa-level 10' $false '' $false
Smoke 'wrong-gpu' '1 "other-model" "Other GPU" 1 aa-mode 1' $false '' $false
Smoke 'driver-rejection-rollback' '1 "fixture-model" "Fixture GPU" 2 aa-mode 1 aa-level 4' $true 'aa-mode 1|rejected aa-level 4|aa-mode 0|' $false
Smoke 'deferred-parent-with-conflict' '1 "fixture-model" "Fixture GPU" 3 chill 0 boost 1 boost-resolution 70' $false 'boost 1|chill 0|boost-resolution 70|' $true
Smoke 'launch-rejection-rollback' '1 "fixture-model" "Fixture GPU" 1 aa-mode 1' $true 'aa-mode 1|aa-mode 0|' $false -MissingExecutableAtLaunch
Smoke 'restore-on-direct-game-exit' '1 "fixture-model" "Fixture GPU" 1 aa-mode 1' $true 'aa-mode 1|' $true -RestoreAtExit
Smoke 'gog-arguments-with-graphics-preset' '1 "fixture-model" "Fixture GPU" 1 aa-mode 1' $true 'aa-mode 1|' $true -Gog -RestoreAtExit

function PixelFormat([string]$name, [string]$decision, [string]$expected) {
    if (!$PixelTests -or $name -notlike $Scenario) { return }
    $folder = Join-Path $root $name
    $data = (New-Item -ItemType Directory -Force (Join-Path $folder 'Data')).FullName
    $app = Join-Path $folder 'RedOverDrive.exe'
    $trace = Join-Path $data 'pixel-format.txt'
    Copy-Item -LiteralPath $Application -Destination $app
    $p = Start-Process -FilePath $app -ArgumentList '--portable' -PassThru
    $script:main = [IntPtr]::Zero
    try {
        $wait = [Diagnostics.Stopwatch]::StartNew()
        while ($main -eq [IntPtr]::Zero -and $wait.ElapsedMilliseconds -lt 6000) {
            Start-Sleep -Milliseconds 50
            $p.Refresh()
            $script:main = $p.MainWindowHandle
        }
        if ($main -eq [IntPtr]::Zero) { throw "No window for $name" }
        Button 'System / Settings'
        Button 'Display'
        Button 'Color Settings'
        ChooseMenuItem 'RGB 4:4:4 Full' 1 2
        $wait.Restart()
        while ([UiCheck]::Button($main, 'Keep Format') -eq [IntPtr]::Zero -and $wait.ElapsedMilliseconds -lt 5000) {
            Start-Sleep -Milliseconds 45
        }
        if ([UiCheck]::Button($main, 'Keep Format') -eq [IntPtr]::Zero) { throw 'Pixel format preview did not start' }
        if ($decision) { Button $decision }
        $wait.Restart()
        do {
            $observed = try { [IO.File]::ReadAllText($trace) -replace '\r?\n','|' }
                        catch [System.IO.IOException] { '' }
            if ($observed -eq $expected -and [UiCheck]::Button($main, 'Refresh') -ne [IntPtr]::Zero) { break }
            Start-Sleep -Milliseconds 100
        } while ($wait.ElapsedMilliseconds -lt 19000)
        $text = if ($decision -eq 'Keep Format') { 'RGB 4:4:4 Limited' } else { 'RGB 4:4:4 Full' }
        if ($observed -ne $expected -or [UiCheck]::Button($main, $text) -eq [IntPtr]::Zero) {
            throw "$name expected $expected and $text, observed $observed"
        }
        "PASS $name"
    } finally {
        if (!$p.HasExited) {
            $revert = [UiCheck]::Button($main, 'Revert Format')
            if ($revert -ne [IntPtr]::Zero) {
                $null = [UiCheck]::SendMessage($revert,0xF5,[IntPtr]::Zero,[IntPtr]::Zero)
                Start-Sleep -Milliseconds 300
            }
            $null = [UiCheck]::PostMessage($main,0x10,[IntPtr]::Zero,[IntPtr]::Zero)
            if (!$p.WaitForExit(6000)) { Stop-Process -Id $p.Id }
        }
    }
}
PixelFormat 'pixel-format-revert' 'Revert Format' '4|1|'
PixelFormat 'pixel-format-timeout' '' '4|1|'
PixelFormat 'pixel-format-keep' 'Keep Format' '4|'

if ($SettingsEvents) {
    $data = (New-Item -ItemType Directory -Force (Join-Path $root 'Data')).FullName
    $app = Join-Path $root 'RedOverDrive.exe'
    $source = Join-Path $data 'external-chill.txt'
    $reads = Join-Path $data 'settings-reads.txt'
    [IO.File]::WriteAllText($source, '1')
    Copy-Item -LiteralPath $Application -Destination $app
    $p = Start-Process -FilePath $app -ArgumentList '--portable' -PassThru
    $script:main = [IntPtr]::Zero
    try {
        $wait = [Diagnostics.Stopwatch]::StartNew()
        while ($main -eq [IntPtr]::Zero -and $wait.ElapsedMilliseconds -lt 6000) {
            Start-Sleep -Milliseconds 50
            $p.Refresh()
            $script:main = $p.MainWindowHandle
        }
        if ($main -eq [IntPtr]::Zero) { throw 'No window for settings events' }
        Button 'Gaming'
        Button 'Global Graphics'
        $null = WaitForButton 'Radeon Chill enabled'
        $baselineReads = [IO.File]::ReadAllLines($reads).Count
        [IO.File]::WriteAllText($source, '0')
        $null = WaitForButton 'Radeon Chill disabled'
        Start-Sleep -Milliseconds 850
        $firstReads = [IO.File]::ReadAllLines($reads)
        if ($firstReads.Count -ne $baselineReads + 1 -or $firstReads[-1] -ne 'read') {
            throw 'The event burst did not produce exactly one read without reconnecting'
        }
        Button 'Radeon Boost disabled'
        $null = WaitForButton 'Discard'
        $null = WaitForButton 'Radeon Boost enabled'
        [IO.File]::WriteAllText($source, '1')
        Start-Sleep -Milliseconds 1100
        if ([IO.File]::ReadAllLines($reads).Count -ne $firstReads.Count) { throw 'Refresh ran with a pending edit' }
        $null = WaitForButton 'Radeon Chill disabled'
        $null = WaitForButton 'Radeon Boost enabled'
        Button 'Discard'
        $null = WaitForButton 'Radeon Chill enabled'
        $null = WaitForButton 'Radeon Boost disabled'
        $null = New-Item -ItemType File -Path (Join-Path $data 'silent-settings-events')
        [IO.File]::WriteAllText($source, '0')
        Start-Sleep -Milliseconds 850
        $null = WaitForButton 'Radeon Chill enabled'
        $null = [UiCheck]::PostMessage($main,0x1C,[IntPtr]1,[IntPtr]::Zero)
        $null = WaitForButton 'Radeon Chill disabled'
        if (Test-Path -LiteralPath (Join-Path $data 'writes.txt')) { throw 'Settings refresh wrote to the driver' }
        'PASS coalesced settings refresh, deferred draft, and activation fallback without driver writes'
    } finally {
        if (!$p.HasExited) {
            $discard = [UiCheck]::Button($main, 'Discard')
            if ($discard -ne [IntPtr]::Zero) {
                $null = [UiCheck]::SendMessage($discard,0xF5,[IntPtr]::Zero,[IntPtr]::Zero)
            }
            $null = [UiCheck]::PostMessage($main,0x10,[IntPtr]::Zero,[IntPtr]::Zero)
            if (!$p.WaitForExit(6000)) { Stop-Process -Id $p.Id }
        }
    }
}

if ($MultiGpuTests) {
    $data = (New-Item -ItemType Directory -Force (Join-Path $root 'Data')).FullName
    $app = Join-Path $root 'RedOverDrive.exe'
    $game = Join-Path $root 'TestGame.exe'
    $launch = Join-Path $data 'launched.txt'
    $trace = Join-Path $data 'writes.txt'
    $preferences = Join-Path $data 'preferences.atdata'
    $library = Join-Path $data 'games.atdata'
    $gpu1 = 'GPU 1 ' + [char]0x00b7 + ' Fixture GPU'
    $gpu2 = 'GPU 2 ' + [char]0x00b7 + ' Fixture GPU'
    Copy-Item -LiteralPath $Application -Destination $app
    $null = New-Item -ItemType File -Path (Join-Path $data 'multi-gpu')
    [IO.File]::WriteAllLines($preferences, @('AT-PREFS-2','1500 0 0 0 0 3'), [Text.Encoding]::Unicode)
    $entry = '0 0 "Test game" ' + (Quote-Field $game) + ' "" "fixture arguments" 1 "fixture-model" "Fixture GPU" 2 aa-mode 1 aa-level 3'
    [IO.File]::WriteAllLines($library, @('AT-GAMES-3','1',$entry), [Text.Encoding]::Unicode)

    function OpenGpuFixture {
        $script:p = Start-Process -FilePath $app -ArgumentList '--portable' -PassThru
        $script:main = [IntPtr]::Zero
        $wait = [Diagnostics.Stopwatch]::StartNew()
        do {
            Start-Sleep -Milliseconds 40
            $p.Refresh()
            $script:main = $p.MainWindowHandle
        } while ($main -eq [IntPtr]::Zero -and $wait.ElapsedMilliseconds -lt 6000)
        if ($main -eq [IntPtr]::Zero) { throw 'No multi-GPU fixture window' }
        $null = WaitForButton 'Refresh'
    }
    function CloseGpuFixture {
        if (!$p -or $p.HasExited) { return }
        $keep = [UiCheck]::Button($main, 'Keep Current Graphics')
        if ($keep -ne [IntPtr]::Zero) {
            $null = [UiCheck]::SendMessage($keep, 0xF5, [IntPtr]::Zero, [IntPtr]::Zero)
        }
        $null = [UiCheck]::PostMessage($main,0x10,[IntPtr]::Zero,[IntPtr]::Zero)
        if (!$p.WaitForExit(6000)) { Stop-Process -Id $p.Id }
    }
    function CheckTrace([string]$file, [string]$expected, [int]$milliseconds = 4000) {
        $wait = [Diagnostics.Stopwatch]::StartNew()
        do {
            $actual = try {
                # Polling the trace must allow the simulated driver to append its next phase.
                $stream = [IO.File]::Open($file, 'Open', 'Read', 'ReadWrite')
                try {
                    $reader = [IO.StreamReader]::new($stream)
                    try { $reader.ReadToEnd() -replace '\r?\n','|' } finally { $reader.Dispose() }
                } finally { $stream.Dispose() }
            } catch [IO.IOException] { '' }
            if ($actual -eq $expected) { return }
            Start-Sleep -Milliseconds 40
        } while ($wait.ElapsedMilliseconds -lt $milliseconds)
        throw "Expected '$expected' in $file, observed '$actual'"
    }
    function CheckLaunchBlocked([string]$previousWrites) {
        $launchButton = [UiCheck]::Button($main, 'Launch')
        if ($launchButton -ne [IntPtr]::Zero) {
            $null = [UiCheck]::SendMessage($launchButton, 0xF5, [IntPtr]::Zero, [IntPtr]::Zero)
        }
        Start-Sleep -Milliseconds 800
        if (Test-Path -LiteralPath $launch) { throw 'A game opened without the selected GPU' }
        CheckTrace $trace $previousWrites 80
    }

    $applied = 'fixture-b aa-mode 1|fixture-b aa-level 3|'
    $restored = 'fixture-b aa-level 2|fixture-b aa-mode 0|'
    $nextApplied = 'fixture-b-next aa-mode 1|fixture-b-next aa-level 3|'
    $nextRestored = 'fixture-b-next aa-level 2|fixture-b-next aa-mode 0|'
    try {
        OpenGpuFixture
        $null = WaitForButton 'Select GPU'
        CheckLaunchBlocked ''
        ChooseMenuItem 'Select GPU' 1 2
        $null = WaitForButton $gpu2
        Button 'Global Graphics'
        $null = WaitForButton 'Radeon Chill enabled'
        Button 'Game Library'
        Button 'Launch'
        CheckTrace $launch ($applied + 'arguments fixture arguments')

        ChooseMenuItem $gpu2 0 2
        $null = WaitForButton $gpu1
        $restoreButton = [UiCheck]::Button($main, 'Restore Previous Graphics')
        if ($restoreButton -ne [IntPtr]::Zero) {
            $null = [UiCheck]::SendMessage($restoreButton, 0xF5, [IntPtr]::Zero, [IntPtr]::Zero)
        }
        Start-Sleep -Milliseconds 480
        CheckTrace $trace $applied 80
        Button 'Global Graphics'
        $null = WaitForButton 'Radeon Chill disabled'
        Button 'Game Library'
        ChooseMenuItem $gpu1 1 2
        $null = WaitForButton $gpu2
        Button 'Restore Previous Graphics'
        CheckTrace $trace ($applied + $restored)
        $null = WaitForButton 'Refresh'
        CloseGpuFixture

        Remove-Item -LiteralPath $launch
        $null = New-Item -ItemType File -Path (Join-Path $data 'change-fixture-b-runtime-key')
        OpenGpuFixture
        $null = WaitForButton $gpu2
        Button 'Profile'
        Button 'Launch'
        CheckTrace $launch ($applied + $restored + $nextApplied + 'arguments fixture arguments')
        Button 'Restore Previous Graphics'
        $complete = $applied + $restored + $nextApplied + $nextRestored
        CheckTrace $trace $complete
        $null = WaitForButton 'Refresh'

        Remove-Item -LiteralPath $launch
        $null = New-Item -ItemType File -Path (Join-Path $data 'remove-fixture-b')
        CheckLaunchBlocked $complete
        $null = WaitForButton 'Select GPU'
        CloseGpuFixture

        OpenGpuFixture
        $null = WaitForButton 'Select GPU'
        CheckLaunchBlocked $complete
        'PASS identical adapters, two-phase profile application, exact restoration, durable selection, and missing-GPU protection'
    } finally {
        CloseGpuFixture
    }
}
