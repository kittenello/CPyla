param([ValidateSet("core-only","flask","native-web")][string]$Profile="core-only",[switch]$SkipTests,[switch]$Archive,
      [string]$Generator = "Visual Studio 17 2022",
      [string]$SevenZip = "$env:ProgramFiles/7-Zip/7z.exe")
$ErrorActionPreference="Stop"
Set-Location $PSScriptRoot
function Invoke-Step([string]$Executable, [string[]]$Params){
 & $Executable @Params
 if($LASTEXITCODE){throw "$Executable exited with $LASTEXITCODE"}
}
$d="$PSScriptRoot/build/deps"
New-Item -ItemType Directory -Force $d | Out-Null
$seven=$SevenZip
if(!(Test-Path $seven)){throw "Install 7-Zip x64 before building."}
foreach($dep in (Get-Content release/deps.json -Raw | ConvertFrom-Json)){
 if($dep.name -eq 'python.zip' -and $Profile -ne 'flask'){continue}
 $file="$d/$($dep.name)"
 if((Test-Path -LiteralPath $file) -and (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -eq $dep.sha256){continue}
 Write-Host "Downloading $($dep.name)"
 $part="$file.part"
 $verified=$false
 for($attempt=1;$attempt -le 3;$attempt++){
  & curl.exe -fsSL --retry 2 --retry-all-errors --connect-timeout 25 --max-time 240 -o $part $dep.url
  if(!$LASTEXITCODE -and (Get-FileHash -LiteralPath $part -Algorithm SHA256).Hash -eq $dep.sha256){
   Move-Item -LiteralPath $part -Destination $file -Force
   $verified=$true
   break
  }
  Write-Warning "Download or SHA256 check failed for $($dep.name), attempt $attempt of 3"
  if($attempt -lt 3){Start-Sleep -Seconds (2*$attempt)}
 }
 if(!$verified){throw "Could not obtain a verified copy of $($dep.name)"}
}
$ff="ffmpeg-N-131011-gd65878e7c9-win64-lgpl-shared"
if(!(Test-Path "$d/opencv/build/x64/vc16/bin/opencv_world4120.dll")){
 Invoke-Step $seven @("x","-y","-o$d","$d/opencv.exe","opencv/build/include/*","opencv/build/x64/vc16/bin/opencv_world4120.dll","opencv/build/x64/vc16/lib/opencv_world4120.lib","opencv/LICENSE*")
}
foreach($entry in @("ffmpeg,$ff","ort,ort","dml,dml","adb,platform-tools")){
 $name,$dest=$entry.Split(',')
 if(!(Test-Path "$d/$dest")){
  $dir=if($name -in "ort","dml"){"$d/$name"}else{$d}
  $params=@("x","-y","-o$dir","$d/$name.zip")
  if($name -eq "dml"){$params+=@("bin/x64-win/DirectML.dll","*LICENSE*","-r")}
  Invoke-Step $seven $params
 }
}
$build="build/$Profile"
Invoke-Step cmake @("-S",".","-B",$build,"-G",$Generator,"-A","x64","-DPROFILE=$Profile")
Invoke-Step cmake @("--build",$build,"--config","Release","--parallel","3")
$out="$build/Release"
$vs=& "${env:ProgramFiles(x86)}/Microsoft Visual Studio/Installer/vswhere.exe" -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$crt=(Get-ChildItem "$vs/VC/Redist/MSVC/*/x64/Microsoft.VC143.CRT" -Directory | Sort-Object FullName -Descending | Select-Object -First 1).FullName
foreach($p in "$d/ort/runtimes/win-x64/native/*.dll","$d/dml/bin/x64-win/DirectML.dll","$d/opencv/build/x64/vc16/bin/opencv_world4120.dll","$d/$ff/bin/avcodec*.dll","$d/$ff/bin/avutil*.dll","$d/$ff/bin/swresample*.dll","$d/$ff/bin/swscale*.dll","$crt/*.dll"){
 Copy-Item $p $out -Force
}
if(!$SkipTests){Invoke-Step ctest @("--test-dir",$build,"-C","Release","--output-on-failure")}
$dest="dist/$Profile"
if(Test-Path $dest){$backup="build/previous-$Profile-$([guid]::NewGuid().ToString('N'))";Move-Item -LiteralPath $dest -Destination $backup}
foreach($dir in "","licenses","platform-tools","docs","tests","scrcpy"){New-Item -ItemType Directory -Force "$dest/$dir"|Out-Null}
Copy-Item "$out/*.dll","$out/*.exe","LICENSE","UPSTREAM.md","README.md","MIGRATION.md" $dest
foreach($dir in "images","models","cfg","playstyles"){Copy-Item $dir $dest -Recurse}
Copy-Item "docs/debug_view.png" "$dest/docs"
Copy-Item "tests/match.json","tests/strategy.json","tests/720.h264p","tests/1080.h264p" "$dest/tests"
Copy-Item "scrcpy/scrcpy-server.jar" "$dest/scrcpy"
Copy-Item "$d/platform-tools/adb*","$d/platform-tools/NOTICE.txt","$d/platform-tools/source.properties" "$dest/platform-tools"
Copy-Item "$d/dml/LICENSE.txt" "$dest/licenses/DirectML.txt"
Copy-Item "$d/*-LICENSE","$d/ort/ThirdPartyNotices.txt" "$dest/licenses"
foreach($key in "opencv","dml","ort",$ff){Copy-Item (Get-ChildItem "$d/$key" -Filter 'LICENSE*' -File -Recurse | Select-Object -First 1).FullName "$dest/licenses/$key.txt"}
if($Profile -ne 'core-only'){
 foreach($dir in "static","templates"){Copy-Item $dir $dest -Recurse}
 New-Item -ItemType Directory -Force "$dest/api"|Out-Null
 Copy-Item api/assets "$dest/api" -Recurse
}
if($Profile -eq "flask"){
 Invoke-Step $seven @("x","-y","-o$dest/ui","$d/python.zip")
 @("python311.zip",".","site-packages") | Set-Content "$dest/ui/python311._pth" -Encoding ascii
 Invoke-Step py @("-3.11","-m","pip","install","--disable-pip-version-check","--no-compile","--require-hashes","--only-binary=:all:","--target","$dest/ui/site-packages","-r","ui/requirements.txt")
 Copy-Item ui/app.py "$dest/ui"
 if(Test-Path "$dest/ui/site-packages/bin"){Move-Item -LiteralPath "$dest/ui/site-packages/bin" -Destination "build/ui-entrypoints-$([guid]::NewGuid().ToString('N'))"}
}
if($Archive){
 $suffix=if($Profile -eq "native-web"){"native"}else{$Profile}
 $zip="$PSScriptRoot/dist/CPyla-$suffix-win64.zip"
 if(Test-Path $zip){Move-Item -LiteralPath $zip -Destination "build/old-$([guid]::NewGuid()).zip"}
 Push-Location $dest
 try {Invoke-Step $seven @("a","-tzip","-mx=3",$zip,".\*")} finally {Pop-Location}
}
