# Run only on a clean Windows test desktop.
param([Parameter(Mandatory)][string]$Executable, [switch]$CheckSettings)
$ErrorActionPreference = 'Stop'
Add-Type @'
using System;
using System.Runtime.InteropServices;
public class KeysTest {
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr window);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr owner, int id);
    [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr window, uint message, IntPtr key, IntPtr data);
    [DllImport("user32.dll")] public static extern IntPtr FindWindow(string type, string name);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr window);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern void keybd_event(byte key, byte scan, uint flags, UIntPtr info);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr window, uint message, IntPtr key, IntPtr data);
}
'@
function Wait-Window([string]$type) {
    for ($i = 0; $i -lt 100; $i++) {
        $w = [KeysTest]::FindWindow($type, $null)
        if ($w -ne [IntPtr]::Zero) { return $w }
        Start-Sleep -Milliseconds 50
    }
    throw "Missing window $type"
}
$folder = Join-Path $env:LOCALAPPDATA Kadr
$ini = Join-Path $folder settings.ini
if (Test-Path $ini) { throw 'Use an isolated profile' }
New-Item -ItemType Directory -Force $folder | Out-Null
Set-Content $ini "[Kadr]`r`nOnboarded=1`r`nLanguage=0`r`nUpdateCheck=0`r`nSave=0`r`nCopy=1`r`nUpload=0" -Encoding ascii
try {
    $app = Start-Process $Executable -PassThru
    $tray = Wait-Window Kadr.Tray
    Start-Sleep -Milliseconds 700
    foreach ($shell in 'cmd.exe','powershell.exe') {
        $command = if ($shell -eq 'cmd.exe') { '/k title VyrizTestConsole' }
                   else { '-NoProfile -NoExit -Command "$Host.UI.RawUI.WindowTitle=''VyrizTestConsole''"' }
        $console = Start-Process $shell -ArgumentList $command -PassThru
        try {
            Start-Sleep -Seconds 2
            $console.Refresh()
            $window = $console.MainWindowHandle
            if (!$window.ToInt64()) { $window = [KeysTest]::FindWindow('ConsoleWindowClass','VyrizTestConsole') }
            if (!$window.ToInt64()) { throw "Missing $shell console" }
            [KeysTest]::SetForegroundWindow($window) | Out-Null
            Start-Sleep -Milliseconds 250
            if ([KeysTest]::GetForegroundWindow() -ne $window) { throw "No focus for $shell" }
            [KeysTest]::keybd_event(44,55,1,[UIntPtr]::Zero)
            Start-Sleep -Milliseconds 30
            [KeysTest]::keybd_event(44,55,3,[UIntPtr]::Zero)
            $editor = Wait-Window Kadr.Editor
            if (![KeysTest]::PostMessage($editor,256,[IntPtr]27,[IntPtr]::Zero)) { throw 'Could not send Escape' }
            for ($i = 0; $i -lt 100 -and [KeysTest]::IsWindow($editor); $i++) {
                Start-Sleep -Milliseconds 50
            }
            if ([KeysTest]::IsWindow($editor)) { throw 'Original editor did not close' }
            Start-Sleep -Milliseconds 600
            if ([KeysTest]::FindWindow('Kadr.Editor',$null) -ne [IntPtr]::Zero) { throw 'Editor reopened' }
            Write-Host "PASS Print Screen with $shell in foreground"
        } finally { $console.Kill() }
    }
    if ($CheckSettings) {
        function Command($window, $id) {
            if (![KeysTest]::PostMessage($window,273,[IntPtr]$id,[IntPtr]::Zero)) { throw "Failed command $id" }
            Start-Sleep -Milliseconds 250
        }
        function Check-Box($window, $id) {
            $control = [KeysTest]::GetDlgItem($window,$id)
            if (!$control.ToInt64()) { throw "Missing checkbox $id" }
            [KeysTest]::SendMessage($control,241,[IntPtr]1,[IntPtr]::Zero) | Out-Null
        }
        function Dialog($title) {
            $handle = [KeysTest]::FindWindow('#32770',$title)
            if (!$handle.ToInt64()) { throw "Missing dialog $title" }
            return $handle
        }
        [KeysTest]::PostMessage($tray,32771,[IntPtr]::Zero,[IntPtr]::Zero) | Out-Null
        Start-Sleep -Milliseconds 700
        $version = (Get-Item $Executable).VersionInfo.ProductVersion
        $main = Dialog "Settings $([char]183) Vyriz $version"
        Check-Box $main 110
        Command $main 174
        $advanced = Dialog 'Advanced settings'
        Check-Box $advanced 185
        Command $advanced 210
        $toolbar = Dialog 'Toolbar buttons'
        Command $toolbar 227
        Command $toolbar 1
        $data = Get-Content $ini
        $layout = $data -match '^Toolbar=.+'
        if (!$layout -or $data -notcontains 'Cursor=0' -or $data -notcontains 'Notifications=0') { throw 'Toolbar was not saved in isolation' }
        Command $advanced 2
        Command $main 174
        $advanced = Dialog 'Advanced settings'
        Check-Box $advanced 185
        Command $advanced 1
        $data = Get-Content $ini
        if ($data -notcontains 'Cursor=1' -or $data -notcontains 'Notifications=0' -or $data -notcontains $layout[0]) { throw 'Advanced section was not saved in isolation' }
        Command $main 1
        $data = Get-Content $ini
        if ($data -notcontains 'Cursor=1' -or $data -notcontains 'Notifications=1' -or $data -notcontains $layout[0]) { throw 'Outer draft was lost' }
        Write-Host 'PASS independent Apply, parent Cancel and outer Save'
    }
} finally {
    if ($app -and !$app.HasExited) { $app.Kill(); $app.WaitForExit() }
    Remove-Item $ini
}
