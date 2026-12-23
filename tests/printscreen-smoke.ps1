# Run only on a clean Windows test desktop.
param([Parameter(Mandatory)][string]$Executable)
$ErrorActionPreference = 'Stop'
Add-Type @'
using System;
using System.Runtime.InteropServices;
public class KeysTest {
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
    $null = Wait-Window Kadr.Tray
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
            [KeysTest]::PostMessage($editor,256,[IntPtr]27,[IntPtr]::Zero) | Out-Null
            Start-Sleep -Milliseconds 600
            if ([KeysTest]::FindWindow('Kadr.Editor',$null) -ne [IntPtr]::Zero) { throw 'Editor reopened' }
            Write-Host "PASS Print Screen with $shell in foreground"
        } finally { $console.Kill() }
    }
} finally {
    if ($app -and !$app.HasExited) { $app.Kill(); $app.WaitForExit() }
    Remove-Item $ini
}
