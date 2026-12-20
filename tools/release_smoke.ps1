<#
.SYNOPSIS
Smoke test of a release zip in a fresh folder: what RELEASE_CHECKLIST.md's "Smoke test the zip" step runs.

.DESCRIPTION
Unzips the release zip into a new folder under -Work, then, with a fresh user folder:
  1. moh_frontline.exe --version     must name the zip's version and commit
  2. --verify-disc DISC              must call the image a good dump
  3. a headless lockstep run         starts campaign level 1 and plays -Frames frames; must exit 0 and write a log
Prints PASS or FAIL for each and exits 0 only if all pass. It opens no window and changes nothing outside -Work.
Runs in Windows PowerShell 5.1, as a fresh Windows has it, and in PowerShell 7.

.EXAMPLE
powershell -ExecutionPolicy Bypass -File release_smoke.ps1 -Zip .\moh-frontline-0.1.0-abc1234567-windows-x64.zip -Disc "D:\Medal of Honor - Frontline (USA).rvz" -Work C:\smoke

.EXAMPLE
Add -Warp on a PC or virtual machine without a Direct3D 12 or Vulkan graphics card: Windows' software renderer.
#>
param(
    [Parameter(Mandatory = $true)][string]$Zip,
    [Parameter(Mandatory = $true)][string]$Disc,
    [string]$Work = (Join-Path $env:TEMP "moh-frontline-smoke"),
    [int]$Frames = 1200,
    [switch]$Warp
)

$ErrorActionPreference = "Stop"
$failed = 0

function Report([bool]$ok, [string]$what) {
    if ($ok) { Write-Host "PASS  $what" } else { Write-Host "FAIL  $what"; $script:failed++ }
}

# Runs the game (a Windows program, so it is waited for explicitly) and returns its exit code and output.
function RunGame([string]$exe, [string[]]$arguments, [string]$name) {
    $out = Join-Path $Work "$name.out.txt"
    $err = Join-Path $Work "$name.err.txt"
    $quoted = $arguments | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }
    $p = Start-Process -FilePath $exe -ArgumentList $quoted -WorkingDirectory (Split-Path $exe) -NoNewWindow `
        -Wait -PassThru -RedirectStandardOutput $out -RedirectStandardError $err
    $text = (Get-Content -Raw $out -ErrorAction SilentlyContinue) + (Get-Content -Raw $err -ErrorAction SilentlyContinue)
    return @{ Code = $p.ExitCode; Text = "$text" }
}

if (-not (Test-Path -LiteralPath $Zip)) { throw "no zip at $Zip" }
if (-not (Test-Path -LiteralPath $Disc)) { throw "no disc image at $Disc" }
$stamp = Get-Date -Format "yyyyMMdd-HHmmss"
$Work = Join-Path $Work $stamp
New-Item -ItemType Directory -Force -Path $Work | Out-Null
Write-Host "working in $Work"

# The zip holds one folder, moh-frontline-VERSION-COMMIT-windows-x64.
Expand-Archive -LiteralPath $Zip -DestinationPath (Join-Path $Work "game")
$folder = Get-ChildItem (Join-Path $Work "game") -Directory | Select-Object -First 1
$exe = Join-Path $folder.FullName "moh_frontline.exe"
Report (Test-Path $exe) "the zip holds $($folder.Name)\moh_frontline.exe"
foreach ($f in "PLAYING.txt", "LICENSE.txt", "THIRD_PARTY_NOTICES.md", "initial_pipeline_cache.db", "licenses") {
    Report (Test-Path (Join-Path $folder.FullName $f)) "the zip holds $f"
}
foreach ($f in "moh_frontline.debug", "settings.ini", "bindings.ini") {
    Report (-not (Test-Path (Join-Path $folder.FullName $f))) "the zip leaves out $f"
}
if (-not (Test-Path $exe)) { exit 1 }

$m = [regex]::Match($folder.Name, '^moh-frontline-(.+)-([0-9a-f]{10})-windows-x64$')
$user = Join-Path $Work "user"
$graphics = @()
if ($Warp) { $graphics = @("--warp") }

$r = RunGame $exe @("--version") "version"
Report ($r.Code -eq 0 -and $m.Success -and $r.Text.Contains("$($m.Groups[1].Value) ($($m.Groups[2].Value))")) `
    "--version names $($m.Groups[1].Value) ($($m.Groups[2].Value)): $(($r.Text -split "`n" | Where-Object { $_ -match 'PC Port' }) -join ' ')"

$r = RunGame $exe @("--user", $user, "--verify-disc", $Disc) "verify"
Report ($r.Code -eq 0 -and $r.Text -match "a good dump") "--verify-disc: exit $($r.Code)"

$r = RunGame $exe (@("--user", $user, "--headless", "--lockstep", "--level", "1", "--exit-after", "$Frames") + $graphics + @($Disc)) "play"
$log = Join-Path $user "logs\moh_frontline.log"
Report ($r.Code -eq 0) "headless run of level 1 for $Frames frames: exit $($r.Code)"
Report (Test-Path $log) "the log is written to the user folder ($log)"
$dumps = @(Get-ChildItem (Join-Path $user "logs") -Filter "crash-*.dmp" -ErrorAction SilentlyContinue)
Report ($dumps.Count -eq 0) "no crash dump"

if ($failed -eq 0) { Write-Host "all passed"; exit 0 }
Write-Host "$failed failed; the output of each run is in $Work"
exit 1
