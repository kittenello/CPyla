param([string]$EnvRoot,[string]$Build,[string]$Target,[string]$PythonZip,[string]$AdbZip,[string]$ImGui)
$ErrorActionPreference='Stop'
New-Item -ItemType Directory -Force $Target | Out-Null
if (!(Test-Path "$Target/python311.dll")) {
    Expand-Archive $PythonZip $Target
    Expand-Archive $AdbZip $Target
    @('python311.zip','.','Lib/site-packages','Lib/site-packages/win32','Lib/site-packages/win32/lib','Lib/site-packages/Pythonwin','import site') | Set-Content "$Target/python311._pth" -Encoding ascii
    New-Item -ItemType Directory -Force "$Target/Lib/site-packages" | Out-Null
    Get-ChildItem "$EnvRoot/Lib/site-packages" -Exclude pip*,setuptools*,pybind11*,__pycache__ | Copy-Item -Destination "$Target/Lib/site-packages" -Recurse -Force
    Copy-Item "$Target/Lib/site-packages/pywin32_system32/*.dll" $Target
}
Copy-Item "$ImGui/LICENSE.txt" "$Target/ImGui-LICENSE.txt"
Copy-Item "$PSScriptRoot/*.py","$PSScriptRoot/LICENSE","$PSScriptRoot/README.md","$PSScriptRoot/UPSTREAM.md" $Target -Force
foreach ($dir in 'api','webui','static','templates','playstyles','scrcpy','images','models','cfg') {
    if ($dir -eq 'cfg' -and (Test-Path "$Target/cfg")) {continue}
    Copy-Item "$PSScriptRoot/$dir" $Target -Recurse -Force
}
if(Test-Path "$Build/Release/CPyla.exe"){Copy-Item "$Build/Release/CPyla.exe" $Target -Force}
