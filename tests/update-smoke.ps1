param(
    [Parameter(Mandatory)][string]$Probe,
    [Parameter(Mandatory)][string]$PackageDir,
    [Parameter(Mandatory)][ValidateSet("x86", "x64")][string]$Arch,
    [Parameter(Mandatory)][string]$OutputDir,
    [switch]$Live,
    [string]$PreviousExe
)
$ErrorActionPreference = 'Stop'
$probePath = (Resolve-Path $Probe).Path
$PackageDir = (Resolve-Path $PackageDir).Path
$packageExe = Join-Path $PackageDir "Vyriz-$Arch.exe"
$packageVersion = [Diagnostics.FileVersionInfo]::GetVersionInfo($packageExe).ProductVersion
if ($packageVersion -notmatch '^\d+\.\d+\.\d+$') { throw 'Expected a versioned Vyriz executable in the test package' }
$utf8 = [Text.UTF8Encoding]::new($false)
$nl = [string][char]10
$profileDir = Join-Path $env:LOCALAPPDATA 'Kadr'
$settings = Join-Path $profileDir 'settings.ini'
$backup = Join-Path $profileDir 'vyriz-update-smoke-backup.ini'

function Wait-Until([scriptblock]$Condition, [int]$Seconds, [string]$Message) {
    $deadline = [DateTime]::UtcNow.AddSeconds($Seconds)
    do {
        if (& $Condition) { Write-Host "PASS $Message"; return }
        Start-Sleep -Milliseconds 100
    } while ([DateTime]::UtcNow -lt $deadline)
    throw $Message
}

function File-Row([string]$Target, [string]$Asset, [string]$Path) {
    $size = (Get-Item -LiteralPath $Path).Length
    $hash = (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
    return "$Arch $Target $Asset $size $hash"
}

function Same-File([string]$A, [string]$B) {
    return (Test-Path -LiteralPath $A) -and (Test-Path -LiteralPath $B) -and
        ((Get-FileHash -LiteralPath $A).Hash -eq (Get-FileHash -LiteralPath $B).Hash)
}

function Run-Probe([string]$Executable, [string]$Argument, [int]$Seconds) {
    $parent = Start-Process -FilePath $Executable -ArgumentList $Argument -WorkingDirectory (Split-Path $Executable) -NoNewWindow -PassThru
    if (!$parent.WaitForExit($Seconds * 1000) -or $parent.ExitCode) { throw "Probe failed for $Argument" }
}

function Write-Fixture([string]$Dir, [bool]$Broken) {
    $stage = Join-Path $Dir '.vyriz-update'
    $files = Join-Path $Dir 'Vyriz-files'
    New-Item -ItemType Directory -Force $stage, $files | Out-Null
    [IO.File]::WriteAllText((Join-Path $stage 'vyriz-stage-1'), "Vyriz update workspace$nl", $utf8)
    [IO.File]::WriteAllText((Join-Path $files 'levels.txt'), 'previous payload', $utf8)
    [IO.File]::WriteAllText((Join-Path $stage '0.bin'), 'changed payload', $utf8)
    [IO.File]::WriteAllText((Join-Path $stage '1.bin'), 'new nested payload', $utf8)
    $app = Join-Path $stage '3.bin'
    if ($Broken) { [IO.File]::WriteAllText($app, 'bad executable', $utf8) }
    else { Copy-Item -LiteralPath $packageExe -Destination $app }
    $rows = @(
        'VYRIZ-UPDATE-1',
        $packageVersion,
        (File-Row 'Vyriz-files/levels.txt' 'levels.txt' (Join-Path $stage '0.bin')),
        (File-Row 'Vyriz-files/addons/new.txt' 'new.txt' (Join-Path $stage '1.bin')),
        (File-Row "recorder-$Arch.exe" "recorder-$Arch.exe" (Join-Path $Dir "recorder-$Arch.exe")),
        (File-Row '@app' "Vyriz-$Arch.exe" $app),
        '',
        'Update integration test release notes.'
    )
    [IO.File]::WriteAllText((Join-Path $stage 'manifest.txt'), ($rows -join $nl) + $nl, $utf8)
}

New-Item -ItemType Directory -Force $profileDir, $OutputDir | Out-Null
$hadSettings = Test-Path -LiteralPath $settings
if ($hadSettings) { Move-Item -LiteralPath $settings -Destination $backup }
try {
    if ($PreviousExe -and !$Live) { throw 'PreviousExe requires a live release test' }
    $config = @('[Kadr]', 'Onboarded=1', 'Language=0', 'UpdateCheck=0', 'UpdateNews=1', '')
    if ($PreviousExe) { $config = @('[Kadr]', 'Onboarded=1', 'Language=0', 'UpdateCheck=1', 'UpdateAutomatic=1', 'UpdateNews=1', '') }
    [IO.File]::WriteAllText($settings, ($config -join [Environment]::NewLine), [Text.Encoding]::Unicode)
    $cases = if ($Live) { @('live') } else { @('success', 'rollback', 'recovery') }
    foreach ($case in $cases) {
        $dir = Join-Path $OutputDir $case
        New-Item -ItemType Directory $dir | Out-Null
        $exe = Join-Path $dir 'Vyriz.exe'
        $stage = Join-Path $dir '.vyriz-update'
        $oldExe = if ($PreviousExe) { (Resolve-Path $PreviousExe).Path } else { $probePath }
        Copy-Item -LiteralPath $oldExe -Destination $exe
        Copy-Item -LiteralPath (Join-Path $PackageDir "recorder-$Arch.exe") -Destination $dir
        $recorder = Join-Path $dir "recorder-$Arch.exe"
        $recorderTime = (Get-Item -LiteralPath $recorder).LastWriteTimeUtc
        if ($case -eq 'live') {
            if ($PreviousExe) {
                Start-Process -FilePath $exe -WorkingDirectory $dir
                Write-Host 'PASS previous public Vyriz started with automatic updates enabled'
            } else { Run-Probe $exe 'live-update' 165 }
        } else {
            Write-Fixture $dir ($case -eq 'rollback')
            if ($case -eq 'recovery') {
                Copy-Item -LiteralPath $probePath -Destination (Join-Path $stage 'worker.exe')
                $existing = Join-Path $dir 'Vyriz-files/levels.txt'
                Copy-Item -LiteralPath $existing -Destination (Join-Path $stage '0.bak')
                Move-Item -LiteralPath (Join-Path $stage '0.bin') -Destination $existing -Force
                [IO.File]::WriteAllText((Join-Path $stage 'journal'), 'R---', $utf8)
            }
            Run-Probe $exe $case 12
        }
        if ($case -eq 'rollback' -or $case -eq 'recovery') {
            Wait-Until { Test-Path -LiteralPath (Join-Path $dir 'restored.flag') } 40 "previous version relaunched after $case"
            if (!(Same-File $exe $probePath)) { throw 'Previous executable was not restored' }
            if ((Get-Content -LiteralPath (Join-Path $dir 'Vyriz-files/levels.txt') -Raw) -ne 'previous payload') {
                throw 'Previous managed file was not restored'
            }
            if (Test-Path -LiteralPath (Join-Path $dir 'Vyriz-files/addons/new.txt')) {
                throw 'New file was not rolled back'
            }
        } else {
            Wait-Until { (Same-File $exe $packageExe) -and
                !(Test-Path -LiteralPath (Join-Path $stage 'journal')) } 50 'verified executable installed and acknowledged'
            if ($case -eq 'success') {
                if ((Get-Content -LiteralPath (Join-Path $dir 'Vyriz-files/levels.txt') -Raw) -ne 'changed payload' -or
                    (Get-Content -LiteralPath (Join-Path $dir 'Vyriz-files/addons/new.txt') -Raw) -ne 'new nested payload') {
                    throw 'Managed files were not installed'
                }
                Write-Host 'PASS existing managed file was replaced and new nested file was installed'
            }
            Run-Probe $probePath 'close-vyriz' 12
        }
        if (!(Same-File $recorder (Join-Path $PackageDir "recorder-$Arch.exe")) -or
            (Get-Item -LiteralPath $recorder).LastWriteTimeUtc -ne $recorderTime) {
            throw 'Unchanged recorder was unexpectedly modified'
        }
    }
} finally {
    Get-Process -Name 'Vyriz' -ErrorAction SilentlyContinue | Where-Object {
        $_.Path -and $_.Path.StartsWith($OutputDir + [IO.Path]::DirectorySeparatorChar)
    } | Stop-Process -Force
    Remove-Item -LiteralPath $settings -ErrorAction SilentlyContinue
    if ($hadSettings) { Move-Item -LiteralPath $backup -Destination $settings }
}
