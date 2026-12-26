#requires -Version 5.1
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Application,
    [ValidateSet("midi", "stack")][string]$Theme = "midi"
)
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
if (-not ("MuckeVisualProbe.Session" -as [type])) {
    Add-Type -ReferencedAssemblies @(
        [System.Windows.Automation.AutomationElement].Assembly.Location
        [System.Windows.Automation.AutomationIdentifier].Assembly.Location
        if ($PSVersionTable.PSEdition -eq "Core") {
            "System.Threading.Thread.dll"
            "System.ComponentModel.Primitives.dll"
            "System.Runtime.InteropServices.dll"
            "Microsoft.Win32.Primitives.dll"
        } else {
            [System.ComponentModel.Win32Exception].Assembly.Location
        }
    ) -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Threading;
using System.Windows.Automation;

namespace MuckeVisualProbe {
    public static class Session {
        [StructLayout(LayoutKind.Sequential)]
        private struct UserObjectFlags {
            public int Inherit;
            public int Reserved;
            public uint Flags;
        }

        [DllImport("user32.dll", SetLastError = true)]
        private static extern IntPtr GetProcessWindowStation();

        [DllImport("user32.dll", SetLastError = true, ExactSpelling = true)]
        private static extern bool GetUserObjectInformationW(IntPtr handle, int index,
            out UserObjectFlags information, uint length, out uint needed);

        private delegate bool EnumCallback(IntPtr hwnd, IntPtr param);
        [DllImport("user32.dll")] private static extern bool EnumWindows(EnumCallback callback, IntPtr param);
        [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
        [DllImport("user32.dll")] private static extern bool IsWindowVisible(IntPtr hwnd);
        [DllImport("user32.dll")] private static extern int GetWindowTextW(IntPtr hwnd, [Out, MarshalAs(UnmanagedType.LPWStr)] System.Text.StringBuilder text, int limit);
        [DllImport("user32.dll")] private static extern bool ShowWindowAsync(IntPtr hwnd, int show);
        [DllImport("user32.dll")] private static extern bool PostMessageW(IntPtr hwnd, uint message, IntPtr w, IntPtr l);

        // Process.MainWindowHandle kann auf einem SSH-Desktop leer bleiben.
        public static IntPtr OwnWindow(uint processId, string caption) {
            IntPtr result = IntPtr.Zero;
            EnumWindows(delegate(IntPtr window, IntPtr ignored) {
                uint pid;
                GetWindowThreadProcessId(window, out pid);
                if (pid != processId) return true;
                var title = new System.Text.StringBuilder(256);
                GetWindowTextW(window, title, title.Capacity);
                if (title.ToString() != caption && title.ToString() != caption + " - Mucke, Baby!") return true;
                // SSH kann das erste Anzeigen eines Fensters unterdrücken.
                if (!IsWindowVisible(window)) ShowWindowAsync(window, 8);
                result = window;
                return false;
            }, IntPtr.Zero);
            return result;
        }

        public static bool Close(uint processId) {
            IntPtr window = OwnWindow(processId, "Mucke, Baby!");
            return window != IntPtr.Zero && PostMessageW(window, 0x0010, IntPtr.Zero, IntPtr.Zero);
        }

        // A visible window station can show the launched app on the user's display.
        public static bool IsVisible() {
            const int flagsIndex = 1;
            const uint visible = 1;
            IntPtr station = GetProcessWindowStation();
            UserObjectFlags flags;
            uint needed;
            if (station == IntPtr.Zero ||
                !GetUserObjectInformationW(station, flagsIndex, out flags,
                    (uint)Marshal.SizeOf(typeof(UserObjectFlags)), out needed))
                throw new Win32Exception(Marshal.GetLastWin32Error());
            return (flags.Flags & visible) != 0;
        }
    }

    public sealed class Invocation {
        private readonly Thread worker;
        private Exception failure;

        public Invocation(InvokePattern pattern) {
            // Some providers block Invoke until the modal dialog closes.
            worker = new Thread(delegate() {
                try { pattern.Invoke(); }
                catch (Exception exception) { failure = exception; }
            });
            worker.IsBackground = true;
            worker.SetApartmentState(ApartmentState.MTA);
            worker.Start();
        }

        public void Finish(int milliseconds) {
            if (!worker.Join(milliseconds))
                throw new TimeoutException("UI Automation Invoke did not return.");
            if (failure != null)
                throw new InvalidOperationException("UI Automation Invoke failed.", failure);
        }
    }
}
'@
}
if ([MuckeVisualProbe.Session]::IsVisible()) {
    throw "Run this test from the noninteractive SSH session. The current window station is visible."
}

function Wait-ForProbe([string]$Label, [scriptblock]$Probe) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $lastUnavailable = $null
    while ($timer.ElapsedMilliseconds -lt 12000) {
        try {
            $result = & $Probe
            if ($result) { return $result }
        } catch [System.Windows.Automation.ElementNotAvailableException] {
            $lastUnavailable = $_.Exception.Message
        }
        Start-Sleep -Milliseconds 100
    }
    throw "Timed out waiting for $Label. $lastUnavailable"
}

function Find-OwnControl($Root, [string]$Name, $ControlType,
    [System.Windows.Automation.TreeScope]$Scope = [System.Windows.Automation.TreeScope]::Descendants) {
    $properties = [System.Windows.Automation.Condition[]]@(
        [System.Windows.Automation.PropertyCondition]::new(
            [System.Windows.Automation.AutomationElement]::ProcessIdProperty, $process.Id)
        [System.Windows.Automation.PropertyCondition]::new(
            [System.Windows.Automation.AutomationElement]::NameProperty, $Name)
        [System.Windows.Automation.PropertyCondition]::new(
            [System.Windows.Automation.AutomationElement]::ControlTypeProperty, $ControlType)
    )
    $condition = [System.Windows.Automation.AndCondition]::new($properties)
    $Root.FindFirst($Scope, $condition)
}

function Require-Pattern($Element, $Pattern) {
    $value = $null
    if (-not $Element.TryGetCurrentPattern($Pattern, [ref]$value)) {
        throw "$($Element.Current.Name) does not expose $($Pattern.ProgrammaticName)."
    }
    $value
}

$applicationPath = (Resolve-Path -LiteralPath $Application).ProviderPath
$profile = Join-Path ([IO.Path]::GetTempPath()) ("mucke-uia-" + [Guid]::NewGuid().ToString("N"))
$data = Join-Path $profile "data"
$cache = Join-Path $profile "cache"
$recordings = Join-Path $profile "recordings"
$process = $null
try {
    New-Item -ItemType Directory -Path $data | Out-Null
    $settings = @{
        autostart = "none"; updateChecks = $false; recordingEnabled = $false; timeshiftEnabled = $false
        closeToTray = $false; language = "en"; uiZoom = 0; selectedTheme = $Theme
    } | ConvertTo-Json
    [IO.File]::WriteAllText((Join-Path $data "settings.json"), $settings)
    $fixture = @'
{"format":"mucke-baby-windows-library","formatVersion":1,"stations":[
{"id":"c4a31e9c-50a6-4d81-9a93-04232c7c912c","name":"Jazz Fixture","url":"http://127.0.0.1:1/jazz","enabled":true},
{"id":"d848dace-6d3e-454d-9949-0e392a7a5a17","name":"Disabled Fixture","url":"http://127.0.0.1:1/disabled","enabled":false}
],"groups":[],"bookmarks":[]}
'@
    [IO.File]::WriteAllText((Join-Path $data "library.json"), $fixture)

    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = $applicationPath
    $start.WorkingDirectory = Split-Path -LiteralPath $applicationPath
    $start.UseShellExecute = $false
    $start.EnvironmentVariables["QT_QPA_PLATFORM"] = "windows"
    $start.Arguments = '--data-dir "{0}" --cache-dir "{1}" --recordings-dir "{2}" --no-autoplay --quit-after 60000' -f
        $data, $cache, $recordings
    $process = [Diagnostics.Process]::Start($start)

    $window = Wait-ForProbe "the spawned app window and its UI Automation provider" {
        $process.Refresh()
        if ($process.HasExited) { throw "The app exited with code $($process.ExitCode) before the UI test." }
        $handle = [MuckeVisualProbe.Session]::OwnWindow($process.Id, "Mucke, Baby!")
        if ($handle -ne [IntPtr]::Zero) {
            $element = [System.Windows.Automation.AutomationElement]::FromHandle($handle)
            if ($null -ne $element -and $element.Current.ProcessId -eq $process.Id) { $element }
        }
    }
    $quickButton = Wait-ForProbe "the Qt quick station button in this SSH session" {
        Find-OwnControl $window "Quick station selection (Ctrl+K)" ([System.Windows.Automation.ControlType]::Button)
    }
    $volume = Wait-ForProbe "the accessible volume slider" {
        Find-OwnControl $window "Volume" ([System.Windows.Automation.ControlType]::Slider)
    }
    $range = Require-Pattern $volume ([System.Windows.Automation.RangeValuePattern]::Pattern)
    if ($range.Current.Minimum -ne 0 -or $range.Current.Maximum -ne 100 -or $range.Current.IsReadOnly) {
        throw "The slider does not expose a writable 0 to 100 range."
    }
    $range.SetValue(34)
    Wait-ForProbe "the changed volume" { $range.Current.Value -eq 34 } | Out-Null

    $open = [MuckeVisualProbe.Invocation]::new(
        (Require-Pattern $quickButton ([System.Windows.Automation.InvokePattern]::Pattern)))
    $findDialog = {
        $handle = [MuckeVisualProbe.Session]::OwnWindow($process.Id, "Quick station selection")
        if ($handle -ne [IntPtr]::Zero) {
            $element = [System.Windows.Automation.AutomationElement]::FromHandle($handle)
            if ($null -ne $element -and $element.Current.ProcessId -eq $process.Id) { $element }
        }
    }
    $dialog = Wait-ForProbe "the quick station dialog" $findDialog
    $search = Wait-ForProbe "the accessible station search" {
        Find-OwnControl $dialog "Search saved stations" ([System.Windows.Automation.ControlType]::Edit)
    }
    $list = Wait-ForProbe "the accessible station list" {
        Find-OwnControl $dialog "Matching stations" ([System.Windows.Automation.ControlType]::List)
    }
    $play = Wait-ForProbe "the accessible play action" {
        Find-OwnControl $dialog "Play station" ([System.Windows.Automation.ControlType]::Button)
    }
    Wait-ForProbe "the enabled fixture station" {
        Find-OwnControl $list "Jazz Fixture" ([System.Windows.Automation.ControlType]::ListItem)
    } | Out-Null
    if (Find-OwnControl $list "Disabled Fixture" ([System.Windows.Automation.ControlType]::ListItem)) {
        throw "The disabled fixture station appears in quick selection."
    }
    $value = Require-Pattern $search ([System.Windows.Automation.ValuePattern]::Pattern)
    $value.SetValue("no-match-509ff051")
    Wait-ForProbe "the disabled Play action after an empty search" { -not $play.Current.IsEnabled } | Out-Null
    $value.SetValue("Jazz")
    Wait-ForProbe "the restored Play action" { $play.Current.IsEnabled } | Out-Null
    $cancel = Wait-ForProbe "the accessible Cancel action" {
        Find-OwnControl $dialog "Cancel" ([System.Windows.Automation.ControlType]::Button)
    }
    $cancelAction = [MuckeVisualProbe.Invocation]::new(
        (Require-Pattern $cancel ([System.Windows.Automation.InvokePattern]::Pattern)))
    $cancelAction.Finish(6000)
    $open.Finish(6000)
    Wait-ForProbe "the closed dialog" {
        -not (& $findDialog)
    } | Out-Null

    if (-not [MuckeVisualProbe.Session]::Close($process.Id) -or -not $process.WaitForExit(6000)) {
        throw "The test app did not close normally."
    }
    if ($process.ExitCode -ne 0) { throw "The test app exited with code $($process.ExitCode)." }
    @{ result = "passed"; theme = $Theme; checked = @("volume range and action", "quick selection dialog",
        "station roles", "search and empty result", "cancel and shutdown") } | ConvertTo-Json -Compress
} finally {
    if ($null -ne $process) {
        if (-not $process.HasExited) {
            $process.Kill()
            $process.WaitForExit()
        }
        $process.Dispose()
    }
    if (Test-Path -LiteralPath $profile) {
        Remove-Item -LiteralPath $profile -Recurse -Force
    }
}
