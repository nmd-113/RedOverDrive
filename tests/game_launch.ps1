param([Parameter(Mandatory)][string]$Application, [Parameter(Mandatory)][string]$Output,
      [string]$Scenario = '*', [switch]$PixelTests, [switch]$SettingsEvents, [switch]$MultiGpuTests,
      [switch]$ShaderCacheTests, [switch]$LauncherRestoreTests, [switch]$ProfileEditTests, [switch]$ThemeTests, [ValidateSet(0,144,192)][int]$LayoutDpi = 0, [ValidateRange(880,1600)][int]$LayoutWidth = 1100)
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
    [DllImport("user32.dll", EntryPoint = "SendMessageW", CharSet = CharSet.Unicode)] public static extern IntPtr SetText(IntPtr window, uint message, IntPtr wparam, string text);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern bool SetProp(IntPtr window, string name, IntPtr value);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr RemoveProp(IntPtr window, string name);
    [DllImport("user32.dll",CharSet = CharSet.Unicode)] public static extern IntPtr FindWindow(string cls, string name);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr window, out uint pid);
    [DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr window, uint command);
    [DllImport("user32.dll")] public static extern IntPtr GetParent(IntPtr window);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr window, int id);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr window, out Rect bounds);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr window, IntPtr dc, uint flags);
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr context);
    [StructLayout(LayoutKind.Sequential)] public struct Rect { public int Left,Top,Right,Bottom; }
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr window);
    [DllImport("user32.dll")] public static extern bool EnableWindow(IntPtr window, bool enabled);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr window);
    public static IntPtr Button(IntPtr parent, string caption) { return Button(parent, caption, false); }
    public static IntPtr Button(IntPtr parent, string caption, bool includeDisabled) {
        return Control(parent, "Button", caption, includeDisabled);
    }
    public static IntPtr Control(IntPtr parent, string cls, string caption, bool includeDisabled) {
        IntPtr found = IntPtr.Zero;
        EnumChildWindows(parent, (window, _) => {
            if (!IsWindowVisible(window) || (!includeDisabled && !IsWindowEnabled(window))) return true;
            var name = new StringBuilder(32);
            GetClassName(window, name, name.Capacity);
            if (name.ToString() != cls) return true;
            var text = new StringBuilder(256);
            GetText(window, 0xD, (IntPtr)text.Capacity, text);
            if (text.ToString() != caption) return true;
            found = window;
            return false;
        }, IntPtr.Zero);
        return found;
    }
    public static IntPtr RowControl(IntPtr parent, IntPtr anchor, string cls, string caption) {
        Rect row;
        if (!GetWindowRect(anchor, out row)) return IntPtr.Zero;
        IntPtr found = IntPtr.Zero;
        EnumChildWindows(parent, (window, _) => {
            if (!IsWindowVisible(window) || !IsWindowEnabled(window)) return true;
            var name = new StringBuilder(32);
            GetClassName(window, name, name.Capacity);
            if (name.ToString() != cls) return true;
            Rect bounds;
            if (!GetWindowRect(window, out bounds) || Math.Abs((bounds.Top + bounds.Bottom) - (row.Top + row.Bottom)) > row.Bottom - row.Top)
                return true;
            if (!String.IsNullOrEmpty(caption)) {
                var text = new StringBuilder(256);
                GetText(window, 0xD, (IntPtr)text.Capacity, text);
                if (text.ToString() != caption) return true;
            }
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

function SetFixtureDpi {
    if (!$LayoutDpi) { return }
    $width = [int]($LayoutWidth * $LayoutDpi / 96)
    $height = [int](650 * $LayoutDpi / 96)
    $null = [UiCheck]::SetProcessDpiAwarenessContext([IntPtr](-4))
    if ([UiCheck]::SendMessage($main, 0x802A, [IntPtr]$LayoutDpi, [IntPtr]($width -bor ($height -shl 16))) -ne [IntPtr]1) {
        throw 'DPI simulator was not handled'
    }
    $bounds = New-Object UiCheck+Rect
    if (![UiCheck]::GetWindowRect($main, [ref]$bounds) -or
        $bounds.Right - $bounds.Left -ne $width -or $bounds.Bottom - $bounds.Top -ne $height) {
        throw "Unexpected fixture dimensions at $LayoutDpi DPI"
    }
}

if ($ThemeTests) {
    if ([IO.Path]::GetFileName($Application) -ne 'RedOverDriveSimulated.exe') {
        throw 'Theme tests require the simulated-driver executable'
    }
    $null = [UiCheck]::SetProcessDpiAwarenessContext([IntPtr](-4))
    Add-Type -AssemblyName System.Drawing
    $data = (New-Item -ItemType Directory -Path (Join-Path $root 'Data')).FullName
    $app = Join-Path $root 'RedOverDrive.exe'
    Copy-Item -LiteralPath $Application -Destination $app
    New-Item -ItemType File -Path (Join-Path $data 'profile-editor-fixture') | Out-Null
    $preferences = Join-Path $data 'preferences.atdata'
    [IO.File]::WriteAllLines($preferences, @('AT-PREFS-2','1500 0 0 0 0 3'), [Text.Encoding]::Unicode)
    [IO.File]::WriteAllLines((Join-Path $data 'games.atdata'), @('AT-GAMES-6','2',
        '0 0 "Theme fixture" "C:/Fixture/Game.exe" "" "" 1 "fixture-model" "Fixture GPU" 3 chill 1 chill-min 60 chill-max 140 0 0 "" ""',
        '1 0 "Zulu Steam fixture" "123456789" "" "" 0 0 0 "" "C:/Fixture/ActualGameProcess.exe"'), [Text.Encoding]::Unicode)

    function StartThemeApp {
        $script:p = Start-Process -FilePath $app -ArgumentList '--portable' -PassThru
        $script:main = [IntPtr]::Zero
        $wait = [Diagnostics.Stopwatch]::StartNew()
        do {
            $p.Refresh()
            $script:main = $p.MainWindowHandle
            if ($main -ne [IntPtr]::Zero -and [UiCheck]::Button($main, 'Refresh') -ne [IntPtr]::Zero) { SetFixtureDpi; return }
            Start-Sleep -Milliseconds 50
        } while (!$p.HasExited -and $wait.ElapsedMilliseconds -lt 6000)
        throw 'Theme fixture did not open'
    }
    function CloseThemeApp {
        if ($p -and !$p.HasExited) {
            $null = [UiCheck]::PostMessage($main, 0x10, [IntPtr]::Zero, [IntPtr]::Zero)
            if (!$p.WaitForExit(6000)) { Stop-Process -Id $p.Id; throw 'Theme fixture did not close' }
        }
    }
    function SelectAppearance {
        Button 'System / Settings'
        Button 'Preferences'
    }
    function CaptureTheme([bool]$light, [string]$name) {
        $view = [UiCheck]::Control($main, 'RedOverDrive.Content', 'Page content', $true)
        $window = New-Object UiCheck+Rect
        $area = New-Object UiCheck+Rect
        if ($view -eq [IntPtr]::Zero -or ![UiCheck]::GetWindowRect($main, [ref]$window) -or
            ![UiCheck]::GetWindowRect($view, [ref]$area)) { throw 'Could not measure the theme fixture' }
        $bitmap = [Drawing.Bitmap]::new($window.Right - $window.Left, $window.Bottom - $window.Top)
        $graphics = [Drawing.Graphics]::FromImage($bitmap)
        try {
            $dc = $graphics.GetHdc()
            try {
                if (![UiCheck]::PrintWindow($main, $dc, 2)) { throw 'Could not capture the theme fixture' }
            } finally { $graphics.ReleaseHdc($dc) }
            $pixel = $bitmap.GetPixel($area.Left - $window.Left + 3, $area.Top - $window.Top + 3)
            $expected = if ($light) { '243,244,246' } else { '17,18,22' }
            if ("$($pixel.R),$($pixel.G),$($pixel.B)" -ne $expected) {
                throw "Theme paint mismatch for $($name): expected $expected"
            }
            $bitmap.Save((Join-Path $root "$name.png"), [Drawing.Imaging.ImageFormat]::Png)
        } finally { $graphics.Dispose(); $bitmap.Dispose() }
    }
    function AssertVisible([string]$caption) {
        $control = [UiCheck]::Button($main, $caption, $true)
        if ($control -eq [IntPtr]::Zero) { throw "Missing $caption" }
        $bounds = New-Object UiCheck+Rect
        $viewport = New-Object UiCheck+Rect
        Start-Sleep -Milliseconds 100
        if (![UiCheck]::GetWindowRect($control, [ref]$bounds) -or
            ![UiCheck]::GetWindowRect([UiCheck]::GetParent($control), [ref]$viewport) -or
            $bounds.Top -lt $viewport.Top -or $bounds.Bottom -gt $viewport.Bottom -or
            $bounds.Left -lt $viewport.Left -or $bounds.Right -gt $viewport.Right) {
            throw "$caption is not fully visible after navigation"
        }
    }
    function AssertTheme([bool]$light, [string]$name) {
        $caption = 'Light theme ' + $(if ($light) { 'enabled' } else { 'disabled' })
        $null = WaitForButton $caption
        CaptureTheme $light $name
    }
    try {
        StartThemeApp
        SelectAppearance
        AssertTheme $false 'legacy-dark'
        Button 'Light theme disabled'
        AssertTheme $true 'enabled-light'
        if ([IO.File]::ReadAllLines($preferences)[0] -ne 'AT-PREFS-4') { throw 'Light theme was not persisted' }
        Button 'Home'
        if ([UiCheck]::Button($main, 'Open Performance', $true) -ne [IntPtr]::Zero) {
            throw 'Redundant Home performance shortcut is still visible'
        }
        $quick = New-Object UiCheck+Rect
        $library = New-Object UiCheck+Rect
        if (![UiCheck]::GetWindowRect((WaitForButton 'Quick Profiles'), [ref]$quick) -or
            ![UiCheck]::GetWindowRect((WaitForButton 'Game Library'), [ref]$library) -or
            [math]::Abs($quick.Top - $library.Top) -gt 1 -or
            [math]::Abs($quick.Bottom - $library.Bottom) -gt 1) {
            throw 'Home cards have inconsistent action alignment'
        }
        CaptureTheme $true 'light-home'
        Button 'Gaming'
        if ([UiCheck]::Button($main, 'Display Settings', $true) -ne [IntPtr]::Zero) {
            throw 'Redundant gaming display shortcut is still visible'
        }
        $search = [UiCheck]::Control($main, 'Edit', '', $false)
        if ($search -eq [IntPtr]::Zero) { throw 'Missing game search box' }
        $null = [UiCheck]::SetText($search, 0xC, [IntPtr]::Zero, 'no matching game')
        if ([UiCheck]::Button($main, 'Profile', $true) -ne [IntPtr]::Zero) {
            throw 'Game search did not filter the list'
        }
        Button 'Clear search'
        $null = WaitForButton 'Profile'
        if ([UiCheck]::IsWindowEnabled([UiCheck]::Button($main, 'Clear search', $true))) {
            throw 'Clear search should be disabled when the search is empty'
        }
        $searchRect = New-Object UiCheck+Rect
        $clearRect = New-Object UiCheck+Rect
        if (![UiCheck]::GetWindowRect($search, [ref]$searchRect) -or
            ![UiCheck]::GetWindowRect([UiCheck]::Button($main, 'Clear search', $true), [ref]$clearRect) -or
            $searchRect.Top -ne $clearRect.Top -or $searchRect.Bottom -ne $clearRect.Bottom -or
            $clearRect.Left -le $searchRect.Right) {
            throw 'Game search and Clear button are misaligned'
        }
        CaptureTheme $true 'light-library'
        $null = [UiCheck]::SetText($search, 0xC, [IntPtr]::Zero, 'ActualGameProcess.exe')
        Button 'Profile'
        Button 'Game Details'
        AssertVisible 'Choose Game Executable'
        AssertVisible 'Remove Game'
        $chooseRect = New-Object UiCheck+Rect
        $removeRect = New-Object UiCheck+Rect
        if (![UiCheck]::GetWindowRect((WaitForButton 'Choose Game Executable'), [ref]$chooseRect) -or
            ![UiCheck]::GetWindowRect((WaitForButton 'Remove Game'), [ref]$removeRect) -or
            [math]::Abs(($removeRect.Top - $chooseRect.Top) - 126 * ($chooseRect.Bottom - $chooseRect.Top) / 34.0) -gt 2) {
            throw 'Steam metadata retains unnecessary spacing or overlaps its actions'
        }
        CaptureTheme $true 'light-steam-details'
        Button 'Game Library'
        if ([UiCheck]::IsWindowEnabled([UiCheck]::Button($main, 'Clear search', $true))) { Button 'Clear search' }
        Button 'Global Graphics'
        Button 'Advanced Settings'
        CaptureTheme $true 'light-graphics'
        Button 'Game Library'
        Button 'Profile'
        Button 'Advanced Settings'
        CaptureTheme $true 'light-profile'
        Button 'System / Settings'
        Button 'Display'
        if ([UiCheck]::Button($main, 'Select Display', $true) -ne [IntPtr]::Zero -or [UiCheck]::Button($main, 'Fixture Monitor', $true) -ne [IntPtr]::Zero) { throw 'Single-display fixture still shows an unnecessary selector' }
        Button 'Color and output'
        AssertVisible 'RGB 4:4:4 Full'
        CaptureTheme $true 'light-display'
        Button 'Resolutions'
        CaptureTheme $true 'light-resolutions'
        Button 'Performance'
        Button 'Metrics'
        CaptureTheme $true 'light-metrics'
        Button 'Tuning'
        CaptureTheme $true 'light-tuning'
        Button 'Profiles'
        CaptureTheme $true 'light-tuning-profiles'
        Button 'Smart Technology'
        CaptureTheme $true 'light-smart'
        Button 'System / Settings'
        Button 'System'
        CaptureTheme $true 'light-system'
        CloseThemeApp
        StartThemeApp
        SelectAppearance
        AssertTheme $true 'restart-light'
        Button 'Light theme enabled'
        AssertTheme $false 'disabled-dark'
        CloseThemeApp
        StartThemeApp
        SelectAppearance
        AssertTheme $false 'restart-dark'
        Button 'Light theme disabled'
        Button 'Reset Preferences'
        AssertTheme $false 'reset-dark'
        if (Test-Path -LiteralPath (Join-Path $data 'writes.txt')) { throw 'Theme changes unexpectedly wrote driver settings' }
        'PASS light theme painting, persistence across restart, return to dark, and reset'
    } finally { CloseThemeApp }
    return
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
    if ([IO.Path]::GetFileName($Application) -ne 'RedOverDriveSimulated.exe') {
        throw 'Fixture menu selection requires the simulated-driver executable'
    }
    if ($index -lt 0 -or $index -ge $count) { throw "Invalid fixture menu index for $caption" }
    $button = WaitForButton $caption
    $property = 'RedOverDrive.Test.MenuChoice'
    if (![UiCheck]::SetProp($button, $property, [IntPtr]($index + 1))) {
        throw "Could not prepare the fixture selection for $caption"
    }
    $null = [UiCheck]::SendMessage($button, 0xF5, [IntPtr]::Zero, [IntPtr]::Zero)
    if ([UiCheck]::RemoveProp($button, $property) -ne [IntPtr]::Zero) {
        throw "The fixture did not consume the selection for $caption"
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
if ($ProfileEditTests) {
    if ([IO.Path]::GetFileName($Application) -ne 'RedOverDriveSimulated.exe') {
        throw 'Game profile editor tests require the simulated-driver executable'
    }
    $folder = Join-Path $root 'profile-edits'
    $data = (New-Item -ItemType Directory -Force (Join-Path $folder 'Data')).FullName
    $app = Join-Path $folder 'RedOverDrive.exe'
    $game = Join-Path $folder 'TestGame.exe'
    Copy-Item -LiteralPath $Application -Destination $app
    Copy-Item -LiteralPath $fixture -Destination $game
    New-Item -ItemType File -Path (Join-Path $data 'profile-editor-fixture') | Out-Null
    New-Item -ItemType File -Path (Join-Path $data 'fan-recovery-fixture') | Out-Null
    [IO.File]::WriteAllLines((Join-Path $data 'preferences.atdata'), @('AT-PREFS-2','1500 0 0 0 0 3'), [Text.Encoding]::Unicode)
    $library = Join-Path $data 'games.atdata'
    $entry = '0 0 "Test game" ' + (Quote-Field $game) + ' "" "" 1 "fixture-model" "Fixture GPU" 3 boost 1 boost-resolution 55 chill-min 50'
    [IO.File]::WriteAllLines($library, @('AT-GAMES-3','1',$entry), [Text.Encoding]::Unicode)

    function AssertProfileValue([string]$field, [bool]$included, [bool]$dirty, [bool]$enabled = $true) {
        $caption = if ($included) { "Clear $field from preset" } else { "Include $field in preset" }
        $action = if ($enabled) { WaitForButton $caption } else { [UiCheck]::Button($main, $caption, $true) }
        if ($action -eq [IntPtr]::Zero -or [UiCheck]::IsWindowEnabled($action) -ne $enabled) {
            throw "Unexpected availability for $caption (enabled=$enabled)"
        }
        $save = [UiCheck]::Button($main, 'Save Profile', $true)
        if ($save -eq [IntPtr]::Zero -or [UiCheck]::IsWindowEnabled($save) -ne $dirty) {
            throw "Unexpected draft state for $field (included=$included, dirty=$dirty)"
        }
        return $action
    }
    function AssertNoPresetAction([string]$field) {
        if ([UiCheck]::Button($main, "Include $field in preset", $true) -ne [IntPtr]::Zero -or
            [UiCheck]::Button($main, "Clear $field from preset", $true) -ne [IntPtr]::Zero) {
            throw "$field had its own preset action"
        }
    }
    function AssertRelatedControl([string]$field, [bool]$enabled, [string]$cls = 'msctls_trackbar32', [string]$caption = $field) {
        AssertNoPresetAction $field
        $control = [UiCheck]::Control($main, $cls, $caption, $true)
        if ($control -eq [IntPtr]::Zero -or [UiCheck]::IsWindowEnabled($control) -ne $enabled) {
            throw "Unexpected availability for $field (enabled=$enabled)"
        }
        return $control
    }
    function ClickRowStep([string]$value, [string]$caption) {
        $anchor = [UiCheck]::Control($main, 'Edit', $value, $false)
        $step = [UiCheck]::RowControl($main, $anchor, 'Button', $caption)
        if ($step -eq [IntPtr]::Zero) { throw "Missing numeric step button for value $value" }
        $null = [UiCheck]::SendMessage($step, 0xF5, [IntPtr]::Zero, [IntPtr]::Zero)
    }
    function AssertDraftState([bool]$dirty, [string]$context, [string]$submit = 'Apply') {
        foreach ($caption in @('Discard', $submit)) {
            $control = [UiCheck]::Button($main, $caption, $true)
            if ($control -eq [IntPtr]::Zero -or [UiCheck]::IsWindowEnabled($control) -ne $dirty) {
                throw "Unexpected $caption state for $context (dirty=$dirty)"
            }
        }
    }
    function GetTitlePosition([string]$caption) {
        Add-Type -AssemblyName System.Drawing
        $null = [UiCheck]::SetProcessDpiAwarenessContext([IntPtr](-4))
        $anchor = [UiCheck]::Button($main, $caption, $true)
        if ($anchor -eq [IntPtr]::Zero) { throw "Missing title anchor $caption" }
        $view = [UiCheck]::GetParent($anchor)
        $row = New-Object UiCheck+Rect
        $area = New-Object UiCheck+Rect
        $window = New-Object UiCheck+Rect
        if (![UiCheck]::GetWindowRect($view, [ref]$area) -or
            ![UiCheck]::GetWindowRect($main, [ref]$window)) { throw 'Could not measure title fixture' }
        for ($i = 0; $i -lt 100; $i++) {
            if (![UiCheck]::GetWindowRect($anchor, [ref]$row)) { throw "Could not measure $caption" }
            $scale = ($row.Bottom - $row.Top) / 34.0
            if ($row.Top - 12*$scale -ge $area.Top -and $row.Bottom + 8*$scale -le $area.Bottom) { break }
            $direction = if ($row.Top -lt $area.Top + 12*$scale) { 0 } else { 1 }
            $null = [UiCheck]::SendMessage($view, 0x115, [IntPtr]$direction, [IntPtr]::Zero)
        }
        if ($i -eq 100) { throw "Could not reveal $caption" }
        $bitmap = [Drawing.Bitmap]::new($window.Right - $window.Left, $window.Bottom - $window.Top)
        $graphics = [Drawing.Graphics]::FromImage($bitmap)
        try {
            $dc = $graphics.GetHdc()
            try {
                if (![UiCheck]::PrintWindow($main, $dc, 2)) { throw "Could not capture $caption" }
            } finally { $graphics.ReleaseHdc($dc) }
            $left = $area.Left - $window.Left + [int](43*$scale)
            $top = $row.Top - $window.Top
            $lines = @(for ($y = -[int](8*$scale); $y -lt [int](30*$scale); $y++) {
                $count = 0
                for ($x = $left; $x -lt $left + [int](130*$scale); $x++) {
                    $pixel = $bitmap.GetPixel($x, $top + $y)
                    if ($pixel.R -gt 210 -and $pixel.G -gt 210 -and $pixel.B -gt 210) { $count++ }
                }
                if ($count) { $y }
            })
            if (!$lines.Count) { throw "Could not locate painted title for $caption" }
            return [pscustomobject]@{
                First = $lines[0]
                Last = $lines[-1]
                Height = $row.Bottom - $row.Top
            }
        } finally { $graphics.Dispose(); $bitmap.Dispose() }
    }
    function AssertTitlePosition([string]$caption, $expected) {
        $actual = GetTitlePosition $caption
        if ([math]::Abs($actual.First - $expected.First) -gt 1 -or
            [math]::Abs($actual.Last - $expected.Last) -gt 1) {
            throw "Title moved for $caption"
        }
    }
    function AssertCenteredTitle($position, [string]$caption) {
        $center = ($position.First + $position.Last) / 2.0
        if ([math]::Abs($center - $position.Height / 2.0) -gt 3 * $position.Height / 34.0) {
            throw "Title is not centered for $caption"
        }
    }
    function TestNumericReversion([string]$field, [string]$baseline, [string]$changed, [string]$equivalent, [string]$submit = 'Apply') {
        $slider = [UiCheck]::Control($main, 'msctls_trackbar32', $field, $false)
        if ($slider -eq [IntPtr]::Zero) { throw "Missing slider for $field" }
        $parent = [UiCheck]::GetParent($slider)
        $start = [UiCheck]::SendMessage($slider, 0x400, [IntPtr]::Zero, [IntPtr]::Zero).ToInt32()
        $null = [UiCheck]::SendMessage($slider, 0x405, [IntPtr]1, [IntPtr]($start + 1))
        $null = [UiCheck]::SendMessage($parent, 0x114, [IntPtr]5, $slider)
        AssertDraftState $true "$field changed with slider" $submit
        $null = [UiCheck]::SendMessage($slider, 0x405, [IntPtr]1, [IntPtr]$start)
        $null = [UiCheck]::SendMessage($parent, 0x114, [IntPtr]5, $slider)
        AssertDraftState $false "$field restored with slider" $submit

        $edit = [UiCheck]::Control($main, 'Edit', $baseline, $false)
        if ($edit -eq [IntPtr]::Zero) { throw "Missing numeric textbox for $field" }
        $null = [UiCheck]::SetText($edit, 0xC, [IntPtr]::Zero, $changed)
        AssertDraftState $true "$field changed with textbox" $submit
        $null = [UiCheck]::SetText($edit, 0xC, [IntPtr]::Zero, $equivalent)
        AssertDraftState $false "$field restored with equivalent numeric text" $submit
    }
    $p = Start-Process -FilePath $app -ArgumentList '--portable' -PassThru
    $main = [IntPtr]::Zero
    try {
        $wait = [Diagnostics.Stopwatch]::StartNew()
        do {
            Start-Sleep -Milliseconds 50
            $p.Refresh()
            $main = $p.MainWindowHandle
        } while ($main -eq [IntPtr]::Zero -and !$p.HasExited -and $wait.ElapsedMilliseconds -lt 6000)
        if ($main -eq [IntPtr]::Zero) { throw 'No window for the game profile editor fixture' }
        SetFixtureDpi
        Button 'Profile'

        # A legacy preset could save one child while inheriting its parent and siblings.
        Button 'Game Details'
        $nameEdit = [UiCheck]::Control($main, 'Edit', 'Test game', $false)
        if ($nameEdit -eq [IntPtr]::Zero) { throw 'Missing profile name edit' }
        $null = [UiCheck]::SetText($nameEdit, 0xC, [IntPtr]::Zero, 'Renamed game')
        Button 'Save Profile'
        $line = [IO.File]::ReadAllLines($library)[-1]
        if ($line -notmatch ' chill-min 50( |$)' -or $line -match ' chill(-max)? ') {
            throw 'Saving a name silently changed the legacy graphics preset'
        }
        ClickRowStep '50' '+'
        Button 'Save Profile'
        $line = [IO.File]::ReadAllLines($library)[-1]
        if ($line -notmatch ' chill 1( |$)' -or $line -notmatch ' chill-min 51( |$)' -or $line -notmatch ' chill-max 140( |$)') {
            throw 'Editing a legacy group did not include its active parent and both limits'
        }
        $minEdit = [UiCheck]::Control($main, 'Edit', '51', $false)
        if ($minEdit -eq [IntPtr]::Zero) { throw 'Missing Chill minimum editor' }
        $null = [UiCheck]::SetText($minEdit, 0xC, [IntPtr]::Zero, '141')
        Button 'Save Profile'
        AssertDraftState $true 'Chill minimum above maximum was rejected' 'Save Profile'
        if ([IO.File]::ReadAllLines($library)[-1] -ne $line) { throw 'An invalid Chill range was saved' }
        $null = [UiCheck]::SetText($minEdit, 0xC, [IntPtr]::Zero, '51')
        AssertDraftState $false 'Invalid Chill range reverted' 'Save Profile'
        Button 'Clear Radeon Chill from preset'
        Button 'Save Profile'
        if ([IO.File]::ReadAllLines($library)[-1] -match ' chill(-min|-max)? ') {
            throw 'Clearing the legacy group left a dependent override'
        }

        # A previously inherited toggle becomes included only while it differs from the GPU.
        $null = AssertProfileValue 'Radeon Chill' $false $false
        $chillMin = 'Chill minimum frame rate'
        $chillMax = 'Chill maximum frame rate'
        $null = AssertRelatedControl $chillMin $false
        $null = AssertRelatedControl $chillMax $false
        Button 'Radeon Chill enabled'
        $null = AssertProfileValue 'Radeon Chill' $true $true
        $null = AssertRelatedControl $chillMin $false
        $null = AssertRelatedControl $chillMax $false
        Button 'Radeon Chill disabled'
        $null = AssertProfileValue 'Radeon Chill' $false $false
        $null = AssertRelatedControl $chillMin $false
        $null = AssertRelatedControl $chillMax $false

        # A readable slider under an inherited Off toggle follows the toggle automatically.
        $relatedTitlePosition = GetTitlePosition 'Sharpen Desktop disabled'
        Button 'Radeon Image Sharpening disabled'
        $null = AssertProfileValue 'Radeon Image Sharpening' $true $true
        $null = AssertRelatedControl 'Image sharpening strength' $true
        $null = AssertRelatedControl 'Sharpen Desktop' $true 'Button' 'Sharpen Desktop disabled'
        AssertTitlePosition 'Sharpen Desktop disabled' $relatedTitlePosition
        ClickRowStep '70' '+'
        Button 'Radeon Image Sharpening enabled'
        $null = AssertProfileValue 'Radeon Image Sharpening' $false $false
        $null = AssertRelatedControl 'Image sharpening strength' $false
        $null = AssertRelatedControl 'Sharpen Desktop' $false 'Button' 'Sharpen Desktop disabled'
        AssertTitlePosition 'Sharpen Desktop disabled' $relatedTitlePosition

        # Editing a saved override back to its saved value keeps membership and clears the draft.
        $null = AssertProfileValue 'Radeon Boost' $true $false
        Button 'Radeon Boost enabled'
        $null = AssertProfileValue 'Radeon Boost' $true $true
        Button 'Radeon Boost disabled'
        $null = AssertProfileValue 'Radeon Boost' $true $false

        # Dropdown menu uses the real Win32 selection flow and returns to the GPU baseline.
        Button 'Advanced Settings'
        ChooseMenuItem 'Use application settings' 1 2
        $null = AssertProfileValue 'Anti-aliasing mode' $true $true
        $aaLevelCaption = '2' + [string][char]0x00d7
        $null = AssertRelatedControl 'Anti-aliasing level' $true 'Button' $aaLevelCaption
        ChooseMenuItem 'Override application settings' 0 2
        $null = AssertProfileValue 'Anti-aliasing mode' $false $false
        $null = AssertRelatedControl 'Anti-aliasing level' $false 'Button' $aaLevelCaption

        # A single action includes the whole active group with both current limits.
        Button 'Include Radeon Chill in preset'
        $null = AssertProfileValue 'Radeon Chill' $true $true
        $chillGroup = @((AssertRelatedControl $chillMin $true), (AssertRelatedControl $chillMax $true))
        $groupBounds = foreach ($control in $chillGroup) {
            $bounds = New-Object UiCheck+Rect
            if (![UiCheck]::GetWindowRect($control, [ref]$bounds)) { throw 'Could not measure Chill rows' }
            $bounds
        }
        if ($groupBounds[0].Left -ne $groupBounds[1].Left -or $groupBounds[0].Bottom -ge $groupBounds[1].Top) {
            throw 'Chill rows should remain in order with aligned sliders'
        }
        ClickRowStep '50' '+'
        Button 'Clear Radeon Chill from preset'
        $null = AssertProfileValue 'Radeon Chill' $false $false
        $null = AssertRelatedControl $chillMin $false
        Button 'Include Radeon Chill in preset'
        ClickRowStep '50' '+'
        Button 'Radeon Chill enabled'
        $null = AssertRelatedControl $chillMin $false
        Button 'Radeon Chill disabled'
        $null = AssertProfileValue 'Radeon Chill' $true $true
        $null = AssertRelatedControl $chillMin $true
        $null = AssertRelatedControl $chillMax $true
        Button 'Save Profile'
        $null = AssertProfileValue 'Radeon Chill' $true $false
        $line = [IO.File]::ReadAllLines($library)[-1]
        if ($line -notmatch ' chill 1( |$)' -or $line -notmatch ' chill-min 51( |$)' -or $line -notmatch ' chill-max 140( |$)' -or
            $line -notmatch ' boost-resolution 55( |$)') {
            throw 'Saving should include both Chill limits and preserve an unavailable saved option'
        }
        ClickRowStep '51' '+'
        AssertDraftState $true 'Chill minimum changed with step button' 'Save Profile'
        ClickRowStep '52' ([string][char]0x2212)
        AssertDraftState $false 'Chill minimum restored with step button' 'Save Profile'
        TestNumericReversion $chillMin '51' '52' '051' 'Save Profile'
        $maxEdit = [UiCheck]::Control($main, 'Edit', '140', $false)
        if ($maxEdit -eq [IntPtr]::Zero) { throw 'Missing Chill maximum textbox' }
        $null = [UiCheck]::SetText($maxEdit, 0xC, [IntPtr]::Zero, '')
        AssertDraftState $false 'Empty grouped textbox kept its saved value' 'Save Profile'
        $minEdit = [UiCheck]::Control($main, 'Edit', '051', $false)
        if ($minEdit -eq [IntPtr]::Zero) { throw 'Missing Chill minimum textbox' }
        $null = [UiCheck]::SetText($minEdit, 0xC, [IntPtr]::Zero, '50')
        Button 'Save Profile'
        $line = [IO.File]::ReadAllLines($library)[-1]
        if ($line -notmatch ' chill-min 50( |$)' -or $line -notmatch ' chill-max 140( |$)') {
            throw 'Using a GPU value or clearing a textbox must not drop a saved Chill limit'
        }
        Button 'Clear Radeon Chill from preset'
        $null = AssertProfileValue 'Radeon Chill' $false $true
        $null = AssertRelatedControl $chillMin $false
        Button 'Save Profile'
        $null = AssertRelatedControl $chillMin $false
        if ([IO.File]::ReadAllLines($library)[-1] -match ' chill(-min|-max)? ') {
            throw 'Clearing the parent left saved Chill limits'
        }

        # Unreadable dependent fields stay unavailable, even when the parent is saved as On.
        $null = AssertProfileValue 'Radeon Boost' $true $false
        AssertNoPresetAction 'Boost resolution'
        Button 'Clear Radeon Boost from preset'
        Button 'Save Profile'
        if ([IO.File]::ReadAllLines($library)[-1] -match ' boost(-resolution)? ') {
            throw 'Clearing Boost did not remove the unavailable saved resolution'
        }

        # Clearing an empty saved preset after an unsaved inclusion must also clear the draft.
        $null = AssertProfileValue 'Radeon Chill' $false $false
        Button 'Radeon Chill enabled'
        $null = AssertProfileValue 'Radeon Chill' $true $true
        Button 'Clear Preset'
        $null = AssertProfileValue 'Radeon Chill' $false $false

        # Capturing an already saved copy of the current driver values must not leave a draft.
        Button 'Copy Current Settings'
        Button 'Save Profile'
        Button 'Copy Current Settings'
        $null = WaitForButton 'Refresh'
        $null = AssertProfileValue 'Radeon Chill' $true $false
        Button 'Clear Preset'
        Button 'Save Profile'
        $null = AssertProfileValue 'Radeon Chill' $false $false

        Button 'Global Graphics'
        AssertDraftState $false 'Global Graphics initial state'
        $titlePosition = GetTitlePosition 'Radeon Chill enabled'
        AssertCenteredTitle $titlePosition 'Radeon Chill'
        Button 'Radeon Chill enabled'
        AssertDraftState $true 'Global Graphics toggle changed'
        AssertTitlePosition 'Radeon Chill disabled' $titlePosition
        Button 'Radeon Chill disabled'
        AssertDraftState $false 'Global Graphics toggle restored'
        AssertTitlePosition 'Radeon Chill enabled' $titlePosition
        TestNumericReversion 'Chill minimum frame rate' '50' '51' '050'
        Button 'Advanced Settings'
        $titlePosition = GetTitlePosition 'Use application settings'
        AssertCenteredTitle $titlePosition 'Anti-aliasing mode'
        ChooseMenuItem 'Use application settings' 1 2
        AssertDraftState $true 'Global Graphics dropdown changed'
        AssertTitlePosition 'Override application settings' $titlePosition
        ChooseMenuItem 'Override application settings' 0 2
        AssertDraftState $false 'Global Graphics dropdown restored'
        AssertTitlePosition 'Use application settings' $titlePosition

        Button 'System / Settings'
        Button 'Display'
        AssertDraftState $false 'Display initial state'
        $titlePosition = GetTitlePosition 'AMD FreeSync enabled'
        Button 'AMD FreeSync enabled'
        AssertDraftState $true 'Display toggle changed'
        AssertTitlePosition 'AMD FreeSync disabled' $titlePosition
        Button 'AMD FreeSync disabled'
        AssertDraftState $false 'Display toggle restored'
        AssertTitlePosition 'AMD FreeSync enabled' $titlePosition
        Button 'Color and output'
        TestNumericReversion 'Color brightness' '17' '18' '017'
        $gamma = [UiCheck]::Control($main, 'Edit', '', $false)
        if ($gamma -eq [IntPtr]::Zero) { throw 'Missing gamma textbox' }
        $null = [UiCheck]::SetText($gamma, 0xC, [IntPtr]::Zero, '2.410')
        AssertDraftState $true 'Gamma changed' 'Apply Gamma'
        $null = [UiCheck]::SetText($gamma, 0xC, [IntPtr]::Zero, '2.4')
        AssertDraftState $false 'Gamma restored' 'Apply Gamma'

        Button 'Performance'
        Button 'Tuning'
        AssertDraftState $false 'Tuning initial state'
        TestNumericReversion 'Maximum frequency' '1000' '1001' '01000'
        $fan = [UiCheck]::Control($main, 'Edit', '75', $false)
        if ($fan -eq [IntPtr]::Zero) { throw 'Missing fan curve temperature textbox' }
        $null = [UiCheck]::SetText($fan, 0xC, [IntPtr]::Zero, '76')
        AssertDraftState $true 'Fan point changed'
        $null = [UiCheck]::SetText($fan, 0xC, [IntPtr]::Zero, '075')
        AssertDraftState $false 'Fan point restored with equivalent numeric text'
        Button 'Profiles'
        ChooseMenuItem 'Load Recovery' 0 1
        AssertDraftState $true 'Imported changed fan point'
        $fan = [UiCheck]::Control($main, 'Edit', '76', $false)
        if ($fan -eq [IntPtr]::Zero) { throw 'Recovered fan temperature was not staged' }
        $null = [UiCheck]::SetText($fan, 0xC, [IntPtr]::Zero, '75')
        AssertDraftState $false 'Reverted the only changed fan point after loading recovery'
        if (Test-Path -LiteralPath (Join-Path $data 'writes.txt')) { throw 'Profile editing unexpectedly applied driver settings' }
        'PASS game profile reversion, one action per group, saved Chill limits, grouped row alignment, and unavailable controls'
        'PASS Global Graphics, Display, gamma, Tuning and fan curve baseline reversion'

        Button 'Gaming'
        Button 'Profile'
        Button 'Include Radeon Chill in preset'
        ClickRowStep '50' '+'
        ClickRowStep '140' '+'
        Button 'Radeon Image Sharpening disabled'
        ClickRowStep '70' '+'
        Button 'Sharpen Desktop disabled'
        Button 'FSR frame generation upgrade disabled'
        $null = AssertRelatedControl 'FSR frame generation ratio' $true 'Button' ('2' + [string][char]0x00d7 + ' FSR')
        ChooseMenuItem 'Off unless app specifies' 0 2
        Button 'Enhanced Sync disabled'
        Button 'Advanced Settings'
        Button 'Frame Rate Target Control disabled'
        ClickRowStep '90' '+'
        ChooseMenuItem 'Use application settings' 1 2
        ChooseMenuItem $aaLevelCaption 1 4
        Button 'Morphological anti-aliasing enabled'
        Button 'Anisotropic filtering disabled'
        ChooseMenuItem ('2' + [string][char]0x00d7 + ' AF') 1 2
        ChooseMenuItem 'AMD optimized' 2 3
        ChooseMenuItem ('8' + [string][char]0x00d7 + ' tessellation') 1 2
        Button 'Save Profile'
        $line = [IO.File]::ReadAllLines($library)[-1]
        $changed = [ordered]@{
            'aa-mode' = 1; 'aa-level' = 2; 'anisotropic-filter' = 1; 'anisotropic-level' = 2
            'chill-min' = 51; 'chill-max' = 141; 'enhanced-sync' = 1; 'frame-limit' = 1
            'frame-limit-fps' = 91; 'fsr-frame-gen' = 1; 'morphological-aa' = 0; 'sharpening' = 1
            'sharpness' = 71; 'sharpen-desktop' = 1; 'tessellation-mode' = 2; 'tessellation-level' = 1; 'vsync' = 0
        }
        foreach ($name in $changed.Keys) {
            if ($line -notmatch (' ' + $name + ' ' + $changed[$name] + '( |$)')) { throw "Preset omitted $name" }
        }
        if ($line -notmatch ' chill 1( |$)' -or $line -notmatch ' fsr-frame-gen-ratio 1( |$)') {
            throw 'The preset omitted a fixed or matching value from an active group'
        }

        # A previously saved toggle can become unreadable when its controlling mode changes outside the app.
        New-Item -ItemType File -Path (Join-Path $data 'hide-inactive-morphological-aa') | Out-Null
        Button 'Launch'
        $launched = Join-Path $data 'launched.txt'
        $wait.Restart()
        do {
            $launchText = try { [IO.File]::ReadAllText($launched) } catch [IO.IOException] { '' }
            if ($launchText -match '(?m)^arguments ') { break }
            Start-Sleep -Milliseconds 50
        } while ($wait.ElapsedMilliseconds -lt 8000)
        if ($launchText -notmatch '(?m)^arguments ') { throw 'The grouped preset did not reach game launch' }
        $applied = @(($launchText -split '\r?\n') | Where-Object { $_ -and $_ -notlike 'arguments *' })
        $expected = @($changed.Keys | ForEach-Object { "$_ $($changed[$_])" })
        if (@(Compare-Object @($expected | Sort-Object) @($applied | Sort-Object)).Count) {
            throw "Game saw unexpected graphics writes: $($applied -join ', ')"
        }
        if ([Array]::IndexOf($applied, 'aa-mode 1') -ge [Array]::IndexOf($applied, 'morphological-aa 0')) {
            throw 'The saved Off toggle was written before its mode became readable'
        }

        $denyRestore = Join-Path $data 'fail-group-parent-restore'
        New-Item -ItemType File -Path (Join-Path $data 'hide-inactive-sharpen-desktop') | Out-Null
        New-Item -ItemType File -Path $denyRestore | Out-Null
        Button 'Restore Previous Graphics'
        $null = WaitForButton 'Refresh'
        $partial = @([IO.File]::ReadAllLines((Join-Path $data 'writes.txt')) | Select-Object -Skip $applied.Count)
        if ($partial -notcontains 'sharpness 70' -or $partial -notcontains 'sharpen-desktop 0' -or
            $partial -contains 'sharpening 0') {
            throw 'The first restoration should restore the children and leave the parent eligible for retry'
        }
        Remove-Item -LiteralPath $denyRestore
        Button 'Restore Previous Graphics'
        $null = WaitForButton 'Refresh'
        $restored = @([IO.File]::ReadAllLines((Join-Path $data 'writes.txt')) | Select-Object -Skip $applied.Count)
        $baseline = @(
            'aa-mode 0', 'aa-level 1', 'anisotropic-filter 0', 'anisotropic-level 1', 'chill-min 50', 'chill-max 140',
            'enhanced-sync 0', 'frame-limit 0', 'frame-limit-fps 90', 'fsr-frame-gen 0', 'morphological-aa 1',
            'sharpening 0', 'sharpness 70', 'sharpen-desktop 0', 'tessellation-mode 0', 'tessellation-level 0', 'vsync 1'
        )
        if (@(Compare-Object @($baseline | Sort-Object) @($restored | Sort-Object)).Count) {
            throw "The grouped preset was not fully restored: $($restored -join ', ')"
        }
        foreach ($write in @('sharpness 70', 'sharpen-desktop 0')) {
            if ([Array]::IndexOf($restored, $write) -ge [Array]::IndexOf($restored, 'sharpening 0')) {
                throw "Sharpening was disabled before $write was restored"
            }
        }
        'PASS all simulated graphics groups saved, verified before game launch, restored in dependency order, and retried after rejection'
    } finally {
        if (!$p.HasExited -and $main -ne [IntPtr]::Zero) {
            $discard = [UiCheck]::Button($main, 'Discard')
            if ($discard -ne [IntPtr]::Zero) { $null = [UiCheck]::SendMessage($discard, 0xF5, [IntPtr]::Zero, [IntPtr]::Zero) }
            $null = [UiCheck]::PostMessage($main, 0x10, [IntPtr]::Zero, [IntPtr]::Zero)
            if (!$p.WaitForExit(6000)) { Stop-Process -Id $p.Id }
        }
    }
    return
}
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
            # Win32 modal dialogs disable their owner. Restoration must wait until it is enabled again.
            $null = [UiCheck]::EnableWindow($main, $false)
            try {
                [IO.File]::WriteAllText((Join-Path $data 'exit-game'), '')
                Start-Sleep -Milliseconds 4000
                if ([IO.File]::ReadAllText($trace) -replace '\r?\n','|' -ne 'aa-mode 1|') {
                    throw "$name restored while a modal UI was open"
                }
            } finally { $null = [UiCheck]::EnableWindow($main, $true) }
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
               [switch]$MissingExecutableAtLaunch, [switch]$RestoreAtExit, [switch]$Gog,
               [switch]$PartialFailure, [switch]$PartialRestore) {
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
    $failAfterWrite = Join-Path $data 'fail-graphics-after-write'
    if ($PartialFailure) { New-Item -ItemType File -Path $failAfterWrite | Out-Null }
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
            # The game can start before RedOverDrive finishes saving its launch history.
            $wait.Restart()
            do {
                $history = try { [IO.File]::ReadAllText($library) } catch [System.IO.IOException] { '' }
                if ($history -match '0 [1-9][0-9]+ "Test game"') { break }
                Start-Sleep -Milliseconds 50
            } while ($wait.ElapsedMilliseconds -lt 4000)
            if ($history -notmatch '0 [1-9][0-9]+ "Test game"') { throw "$name lacks launch history" }
        } else {
            Start-Sleep -Milliseconds 600
            if (Test-Path -LiteralPath $launch) { throw "$name launched despite failure" }
            if ([IO.File]::ReadAllText($library) -notmatch '0 0 "Test game"') { throw "$name recorded a blocked launch" }
        }
        $finalTrace = if ($RestoreAtExit) { $expectedTrace + 'aa-mode 0|' } else { $expectedTrace }
        if ($PartialFailure) {
            $null = WaitForButton 'Restore Previous Graphics'
            Remove-Item -LiteralPath $failAfterWrite
            Button 'Restore Previous Graphics'
            $null = WaitForButton 'Refresh'
            $finalTrace += 'chill 1|'
        }
        if ($PartialRestore) {
            New-Item -ItemType File -Path $failAfterWrite | Out-Null
            Button 'Restore Previous Graphics'
            $null = WaitForButton 'Refresh'
            $partial = [IO.File]::ReadAllText($trace) -replace '\r?\n','|'
            if ($partial -ne ($expectedTrace + 'aa-level 1|')) { throw "Unexpected partial restore: $partial" }
            Remove-Item -LiteralPath $failAfterWrite
            Button 'Restore Previous Graphics'
            $null = WaitForButton 'Refresh'
            $finalTrace += 'aa-level 1|aa-mode 0|'
        }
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
Smoke 'recover-confirmed-partial-preset' '1 "fixture-model" "Fixture GPU" 1 chill 0' $true 'chill 0|' $false -PartialFailure
Smoke 'retry-confirmed-partial-restore' '1 "fixture-model" "Fixture GPU" 2 aa-mode 1 aa-level 2' $true 'aa-mode 1|aa-level 2|' $true -PartialRestore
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
        Button 'Color and output'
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
