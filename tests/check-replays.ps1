[CmdletBinding()]
param(
    [ValidateSet("cpu", "gpu", "auto", "cuda", "tensorrt")]
    [string] $Provider = "cpu",
    [string] $Engine = "./build/core-only/Release/cpyla-engine.exe"
)

$ErrorActionPreference = "Stop"
Push-Location (Join-Path $PSScriptRoot "..")
$reference = $null
try {
    $reference = [IO.Path]::GetTempFileName()
    $utf8 = [Text.UTF8Encoding]::new($false)
    $files = @((Get-Item -LiteralPath tests/match.json)) + @(Get-ChildItem tests/replays/*.json -File)
    $frames = $events = $observations = 0
    foreach ($file in $files) {
        $arguments = @("--replay", $file.FullName, "--provider", $Provider)
        $raw = & $Engine @arguments
        if ($LASTEXITCODE) { throw "Replay failed for $file" }
        $json = $raw -join [Environment]::NewLine
        $result = ConvertFrom-Json -InputObject $json
        if ($result.live -ne $false -or !$result.frames.Count) { throw "Invalid replay for $file" }
        $held = @{}
        foreach ($event in $result.touches) {
            if (!$event.id) { continue } # Keyboard and text events have no pointer.
            $id = [string]$event.id
            if ($event.action -eq 0) {
                if ($held.ContainsKey($id)) { throw "Duplicate DOWN for $id in $file" }
                $held[$id] = $true
            } elseif ($event.action -in 1, 2) {
                if (!$held.ContainsKey($id)) { throw "Missing DOWN for $id in $file" }
                if ($event.action -eq 1) { $held.Remove($id) }
            } else {
                throw "Unknown pointer action in $file"
            }
        }
        if ($held.Count) { throw "Missing UP in $file" }
        [IO.File]::WriteAllText($reference, $json, $utf8)
        $again = & $Engine @arguments --compare $reference
        if ($LASTEXITCODE) { throw "Replay was not repeatable for $file" }
        $check = (ConvertFrom-Json -InputObject ($again -join [Environment]::NewLine)).comparison
        if (!$check.equal) { throw "Comparison failed for $file" }
        $frames += $result.frames.Count
        $events += $result.touches.Count
        $observations += $check.observations.compared
    }
    "OK  $($files.Count) replays, $frames frames, $observations observations, $events pointer/text events"
} finally {
    if ($reference) { Remove-Item -LiteralPath $reference -Force }
    Pop-Location
}
