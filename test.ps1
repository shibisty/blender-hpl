<#
.SYNOPSIS
  Tests of the hpl_bridge add-on: unit tests and tests inside Blender (the same tests\run.py).

.EXAMPLE
  test.bat                        # Blender is found by itself (Program Files\Blender Foundation, PATH)
  test.bat -Blender "D:\Blender 5.1\blender.exe"
  test.bat -Python python         # without Blender: unit tests only (numpy needed)
#>
param(
    [string]$Blender = $env:BLENDER,
    [string]$Python = ''
)
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$Run = Join-Path $Root 'tests\run.py'

function Find-Blender {
    $c = @()
    foreach ($base in @($env:ProgramFiles, ${env:ProgramFiles(x86)})) {
        if ($base -and (Test-Path (Join-Path $base 'Blender Foundation'))) {
            $c += Get-ChildItem (Join-Path $base 'Blender Foundation') -Directory |
                  ForEach-Object { Join-Path $_.FullName 'blender.exe' } | Where-Object { Test-Path $_ }
        }
    }
    $cmd = Get-Command blender -ErrorAction SilentlyContinue
    if ($cmd) { $c += $cmd.Source }
    # the newest by file version
    $c | Sort-Object { [version]((Get-Item $_).VersionInfo.FileVersion -replace '[^\d.].*$', '') } -Descending |
        Select-Object -First 1
}

if ($Python) {
    Write-Host "== unit tests ($Python)" -ForegroundColor Cyan
    & $Python $Run -v
    exit $LASTEXITCODE
}

if (-not $Blender) { $Blender = Find-Blender }
if (-not $Blender -or -not (Test-Path $Blender)) {
    Write-Host 'Blender not found: -Blender "path\blender.exe" or the BLENDER variable' -ForegroundColor Red
    exit 2
}
Write-Host "== tests in Blender: $Blender" -ForegroundColor Cyan
& $Blender -b --factory-startup --python-exit-code 1 --python $Run -- -v
$code = $LASTEXITCODE
if ($code -eq 0) { Write-Host '== all tests passed' -ForegroundColor Green }
else { Write-Host "== tests failed (code $code)" -ForegroundColor Red }
exit $code
