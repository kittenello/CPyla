#Requires -Version 7.2
param([Parameter(Mandatory)][string]$Root,[Parameter(Mandatory)][string[]]$Serial,[ValidateRange(1,1440)][int]$Minutes=60)
$ErrorActionPreference='Stop'
$exe=Join-Path $Root 'cpyla-engine.exe'
$log=Join-Path $PWD ("training-"+(Get-Date -Format yyyyMMdd-HHmmss)+".jsonl")
$clock=[Diagnostics.Stopwatch]::StartNew()
while($clock.Elapsed.TotalMinutes -lt $Minutes){
 $any=$false
 for($i=0;$i -lt $Serial.Count;$i++){
  $status=(& $exe --command status --device $Serial[$i] | Out-String | ConvertFrom-Json).runtime
  if(!$status){throw "No response from the engine"}
  $any=$any -or $status.is_running
  $status.device="device-$i"
  $status.PSObject.Properties.Remove('last_error')
  $status.PSObject.Properties.Remove('connection_error')
  $status.PSObject.Properties.Remove('stop_reason')
  $status.PSObject.Properties.Remove('models')
  @{elapsed=$clock.Elapsed.TotalSeconds;runtime=$status} | ConvertTo-Json -Depth 20 -Compress | Add-Content $log
 }
 if(!$any){break}
 Start-Sleep -Seconds 5
}
Write-Host "Elapsed $($clock.Elapsed.TotalSeconds) s. $log"

