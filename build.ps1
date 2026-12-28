$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
function Invoke-BuildStep([string]$Program,[string[]]$Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) {throw "$Program failed with code $LASTEXITCODE"}
}
New-Item -ItemType Directory -Force build | Out-Null
Invoke-BuildStep py @('-3.11','-m','venv','build/env')
$python = "$PSScriptRoot/build/env/Scripts/python.exe"
Invoke-BuildStep $python @('-m','pip','install','-r','requirements.txt','pybind11==3.1.0')
Invoke-BuildStep cmake @('-S','.','-B','build/native','-A','x64',"-DPython_EXECUTABLE=$python")
Invoke-BuildStep cmake @('--build','build/native','--config','Release','--parallel','4')
if (!(Test-Path build/python.zip)) {
    Invoke-WebRequest https://www.python.org/ftp/python/3.11.9/python-3.11.9-embed-amd64.zip -OutFile build/python.zip
}
if (!(Test-Path build/adb.zip)) {
    Invoke-WebRequest https://dl.google.com/android/repository/platform-tools-latest-windows.zip -OutFile build/adb.zip
}
./package.ps1 build/env build/native dist/CPyla-win64 build/python.zip build/adb.zip build/native/_deps/imgui-src
Invoke-BuildStep ./dist/CPyla-win64/CPyla.exe @('--self-test',"$PSScriptRoot/docs/debug_view.png")
