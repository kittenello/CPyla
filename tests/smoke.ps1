#Requires -Version 7.2
param([Parameter(Mandatory)][string]$Root,[switch]$Fixture,[switch]$KeepOpen)
$ErrorActionPreference='Stop'
$Root=(Resolve-Path -LiteralPath $Root).Path
$flask=Test-Path "$Root/ui/app.py"
if($Fixture){
 if(!(Test-Path "$Root/fixture-only.marker")){throw "Use an isolated fixture copy."}
 if((Get-FileHash "$Root/platform-tools/adb.exe").Hash -ne (Get-Content "$Root/fixture-only.marker")){throw "Missing fixture adb"}
}
$env:PATH="$env:SystemRoot\System32;$env:SystemRoot"
$env:LOCALAPPDATA="$Root/test-state"
function Assert-CPyla($Condition,$Detail){if(!$Condition){throw "Check failed: $Detail"}}
function Start-Panel {
 $proc=Start-Process -FilePath "$Root/CPyla.exe" -WindowStyle Hidden -ArgumentList '--no-browser' -PassThru
 for($t=0;$t -lt 200;$t++){
  $file=Get-ChildItem "$env:LOCALAPPDATA/CPyla/*/ui.json" -ErrorAction SilentlyContinue | Select-Object -First 1
  if($file){
   try{
    $ui=Get-Content $file -Raw|ConvertFrom-Json
    $script:url="http://127.0.0.1:$($ui.port)"
    $html=(Invoke-WebRequest "$url/" -TimeoutSec 2 -NoProxy).Content
    $script:secret=([regex]::Match($html,'name="pyla-ui-token" content="([^"]*)"')).Groups[1].Value
    if($secret){$script:uiPid=$ui.pid;return}
   }catch{}
  }
  Start-Sleep -Milliseconds 80
 }
 throw "Panel did not become ready"
}
function Invoke-Panel([string]$Path,[string]$Verb='GET',$Body=$null,[string]$Serial='fixture-11',[int]$Expected=200,[string]$Rid=''){
 $headers=@{"X-Pyla-UI-Token"=$secret;"X-Device"=$Serial}
 if($Rid){$headers['X-Request-ID']=$Rid}
 $request=@{Uri="$url/api/$Path";Headers=$headers;Method=$Verb;TimeoutSec=15;NoProxy=$true;SkipHttpErrorCheck=$true}
 if($null -ne $Body){$request.ContentType='application/json';$request.Body=($Body|ConvertTo-Json -Depth 40 -Compress)}
 $reply=Invoke-WebRequest @request
 if($reply.StatusCode -ne $Expected){throw "$Verb $Path - HTTP $($reply.StatusCode): $($reply.Content.Substring(0,[math]::Min(250,$reply.Content.Length)))"}
 $reply.Content|ConvertFrom-Json -Depth 40
}
$timer=[Diagnostics.Stopwatch]::StartNew()
Start-Panel
$first=$uiPid
Write-Host "panel ready $($timer.ElapsedMilliseconds) ms"
$engine=(Get-Content "$env:LOCALAPPDATA/CPyla/*/engine.json" -Raw|ConvertFrom-Json).pid
try{
 Start-Panel; Assert-CPyla ($uiPid -eq $first) 'duplicate panel'
 $boot=Invoke-Panel bootstrap
 $page=(Invoke-WebRequest "$url/" -NoProxy).Content
 Assert-CPyla ($page.Contains('id="deviceChoice"') -and $page -notmatch 'profileOpen|tipsBand|sidebar-footer|official-note') 'manual device selection without profile or promotions'
 $app=(Invoke-WebRequest "$url/static/js/app.js" -NoProxy).Content
 Assert-CPyla ($app -notmatch 'profile-switcher-card|currentInstances|initializeTips') 'dashboard without profiles or tips'
 $asset=Invoke-WebRequest "$url/static/brand.jpg" -NoProxy
 Assert-CPyla ($asset.StatusCode -eq 200 -and $asset.Headers['Content-Type'] -match 'image/jpeg') 'static JPEG asset'
 Assert-CPyla ($boot.brawlers.Count -ge 100 -and $boot.playstyles.items.Count -ge 6) 'bootstrap'
 Assert-CPyla ((Invoke-WebRequest "$url/api/bootstrap" -SkipHttpErrorCheck -NoProxy).StatusCode -eq 403) 'token guard'
 Assert-CPyla ((Invoke-WebRequest "$url/api/bootstrap" -Headers @{'X-Pyla-UI-Token'=$secret;Origin='http://invalid.local'} -SkipHttpErrorCheck -NoProxy).StatusCode -eq 403) 'origin guard'
 Assert-CPyla ((Invoke-WebRequest "$url/api/assets/brawlers/shelly" -NoProxy).StatusCode -eq 200) 'icon'
 Assert-CPyla ((Invoke-WebRequest "$url/api/assets/support/gamemodes_logos/trio_showdown.webp" -NoProxy).StatusCode -eq 200) 'mode icon'
 $null=Invoke-Panel queue DELETE
 Assert-CPyla ((Invoke-Panel 'runtime/start' POST -Expected 400).code -eq 'EMPTY_QUEUE') 'empty queue'
 $null=Invoke-Panel queue POST @{brawler="shelly";type="wins";push_until=3}
 $null=Invoke-Panel queue POST @{brawler="colt";type="wins";push_until=2}
 $order=Invoke-Panel 'queue/reorder' POST @{order=@('colt','shelly')}
 Assert-CPyla ($order.items[0].brawler -eq 'colt') 'queue reorder'
 $null=Invoke-Panel 'queue/colt' DELETE
 $null=Invoke-Panel 'queue' DELETE -Serial 'fixture-22'
 Assert-CPyla ((Invoke-Panel queue -Serial 'fixture-22').items.Count -eq 0) 'isolation'
 $null=Invoke-Panel 'settings/webhook' PUT @{telegram_token="example-hidden"}
 Assert-CPyla (!((Invoke-Panel 'settings/webhook'|ConvertTo-Json -Depth 35).Contains('example-hidden'))) 'hide webhook secrets'
 $null=Invoke-Panel 'settings/webhook' PUT @{_clear_secrets=@("telegram_token")}
 $null=Invoke-Panel history
 $null=Invoke-Panel 'profile/export' -Expected 404
 $null=Invoke-Panel 'profile/import' POST @{} -Expected 404
 $null=Invoke-Panel 'profile/clone' POST @{} -Expected 404
 Assert-CPyla ((Invoke-Panel 'settings/native' -Serial 'fixture-defaults').menu) 'lobby enabled'
 Assert-CPyla ((Invoke-Panel queue).items[0].automatically_pick) 'auto pick enabled'
 $null=Invoke-Panel 'playstyles/import' POST @{filename='../outside.pyla';content='{}'} -Expected 400
 $null=Invoke-Panel 'settings/native' PUT @{max_age_ms=10000} -Expected 400
 $null=Invoke-Panel 'queue/import' POST @{content='[{"brawler":"shelly","type":"wins","push_until":3}]'}
 $null=Invoke-Panel 'queue/import' POST @{content='[{"brawler":"unknown-brawler"}]'} -Expected 400
 $null=Invoke-Panel 'settings/native' PUT @{tracking=$false} -Rid "save-001"
 $null=Invoke-Panel 'settings/native' PUT @{tracking=$true} -Rid "save-001"
 Assert-CPyla (!(Invoke-Panel 'settings/native').tracking) 'repeat id'
  $null=Invoke-Panel 'history?start_date=2020-02-31' -Expected 400
 $null=Invoke-Panel 'playstyles/active' PUT @{filename="default_up.pyla"}
 $null=Invoke-Panel 'settings/native' PUT @{tracking=$true;menu=$false}
 $null=Invoke-Panel queue POST @{brawler="shelly";type="wins";push_until=3;automatically_pick=$false} -Serial 'default'
 $null=Invoke-Panel 'runtime/start' POST -Serial 'default' -Expected 400
 Assert-CPyla (!(Invoke-Panel queue -Serial 'default').items[0].automatically_pick) 'keep manual selection'
 if($Fixture){
  $ids="fixture-11","fixture-22","fixture-33"
  foreach($id in $ids){
   $null=Invoke-Panel queue POST @{brawler="shelly";type="wins";push_until=3} $id
   $null=Invoke-Panel 'settings/native' PUT @{menu=$false;max_age_ms=350} $id
   $null=Invoke-Panel 'runtime/start' POST -Serial $id
   $null=Invoke-Panel 'runtime/start' POST -Serial $id
  }
  $null=Invoke-Panel 'runtime/pause' POST -Serial 'fixture-22'
  $null=Invoke-Panel 'runtime/start' POST -Serial 'fixture-22'
 }
 if($flask){
  $uiProcess=Get-Process -Id $uiPid
  Assert-CPyla ($uiProcess.Path -eq "$Root\ui\python.exe") "panel path"
  Stop-Process -Id $uiPid
  Start-Sleep -Milliseconds 500
  Assert-CPyla ((Get-Process -Id $engine).Path -eq "$Root\cpyla-engine.exe") 'engine did not survive'
  Start-Panel; Assert-CPyla ($uiPid -ne $first) 'Flask restart'
  Assert-CPyla ((Invoke-Panel queue).items.Count -eq 1) 'queue on reconnect'
 }
 if($Fixture){
  Start-Sleep -Seconds 13
  $a=Invoke-Panel instances
  $a.items | Select-Object device,state,frame_id,age_ms,stale,dropped,screen,last_error | Format-Table | Out-Host
  Assert-CPyla (($a.items | Where-Object device -eq 'fixture-33').state -eq 'error') 'fragmented header timeout'
  $a.items | ConvertTo-Json -Depth 20 | Set-Content "$Root/session-report.json"
  foreach($id in $ids[0..1]){
   $r=(Invoke-Panel 'runtime/status' -Serial $id).runtime
   Assert-CPyla ($r.frame_id -gt 3 -and $r.screen -eq "match") "$id stream $($r.last_error)"
   $null=Invoke-Panel 'runtime/pause' POST -Serial $id
   Start-Sleep -Milliseconds 250
   $null=Invoke-Panel 'runtime/start' POST -Serial $id
  }
  Start-Sleep -Milliseconds 600
  foreach($id in $ids){
   $null=Invoke-Panel 'runtime/stop' POST -Serial $id
   $null=Invoke-Panel 'runtime/stop' POST -Serial $id
   if($id -eq "fixture-33"){continue}
   $bytes=[IO.File]::ReadAllBytes("$Root/$id.touch")
   Assert-CPyla ($bytes.Length -gt 32 -and $bytes.Length%32 -eq 0) "control bytes"
   $held=@{}
   for($k=0;$k -lt $bytes.Length;$k+=32){
    $pointer=$bytes[$k+9];$action=$bytes[$k+1]
    if($action -eq 0){Assert-CPyla (!$held.ContainsKey($pointer)) "double down"; $held[$pointer]=$true}
    if($action -eq 1){Assert-CPyla $held.ContainsKey($pointer) "unexpected up";$held.Remove($pointer)}
   }
   Assert-CPyla ($held.Count -eq 0) 'pointer left down'
   Write-Host "$id - $($bytes.Length/32) packets, 0 held"
  }
 }
 if($Fixture){
  $null=Invoke-Panel 'runtime/start' POST
  $null=Invoke-Panel 'runtime/stop' POST
  Assert-CPyla (!(Invoke-Panel 'runtime/status').runtime.is_running) 'stop during model startup'
 }
 Write-Host "smoke PASS, Flask=$flask, simulated=$Fixture, $($timer.Elapsed.TotalSeconds) s"
 if($KeepOpen){Write-Host $url}
}finally{
 if(!$KeepOpen){
  $null=Invoke-Panel exit POST
  Start-Sleep -Milliseconds 1000
  Assert-CPyla (!(Get-Process -Id $engine -ErrorAction SilentlyContinue)) 'engine exit'
  Assert-CPyla (!(Get-Process -Id $uiPid -ErrorAction SilentlyContinue)) 'UI exit'
 }
}
