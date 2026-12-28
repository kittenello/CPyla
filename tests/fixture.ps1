#Requires -Version 7.2
param([Parameter(Mandatory)][string]$Archive)
$ErrorActionPreference='Stop'
$root=Join-Path ([IO.Path]::GetTempPath()) ("CPyla-lab-"+[guid]::NewGuid().ToString("N"))
$copy=Join-Path $root "isolated"
New-Item -ItemType Directory -Path $copy -Force | Out-Null
$archivePath=(Resolve-Path -LiteralPath $Archive).Path
& tar.exe -xf $archivePath -C $copy
if($LASTEXITCODE){throw "Archive failed"}
if(!(Test-Path "$copy/CPyla.exe") -or !(Test-Path "$copy/platform-tools/adb.exe")){throw "Pass a CPyla UI build"}
& g++.exe -std=c++23 -O2 -static "$PSScriptRoot/fixture_adb.cpp" -lws2_32 -o "$root/fixture-adb.exe"
if($LASTEXITCODE){throw "g++ fixture build failed"}
Copy-Item -LiteralPath "$root/fixture-adb.exe" -Destination "$copy/platform-tools/adb.exe" -Force
Copy-Item -LiteralPath "$PSScriptRoot/reference.h264p" -Destination "$copy/tests"
(Get-FileHash "$root/fixture-adb.exe").Hash | Set-Content "$copy/fixture-only.marker"
Write-Host "Test-only directory $copy"
& "$PSScriptRoot/smoke.ps1" -Root $copy -Fixture

