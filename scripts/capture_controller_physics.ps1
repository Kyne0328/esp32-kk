param(
    [ValidateRange(0,3)]
    [int]$Slot = 0,
    [string]$OutputDir = "captures/cyclone2"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$capture = Join-Path $root "scripts/capture_xinput.py"
$analyze = Join-Path $root "scripts/analyze_stick_physics.py"

function Invoke-Capture {
    param(
        [string]$Name,
        [int]$Seconds,
        [string]$Scenario,
        [string[]]$Instructions
    )

    Write-Host ""
    Write-Host "=== $Name ===" -ForegroundColor Cyan
    foreach ($line in $Instructions) {
        Write-Host " - $line"
    }
    Read-Host "Press Enter when you are ready"

    $csv = Join-Path $OutputDir "$Name.csv"
    $json = Join-Path $OutputDir "$Name.json"
    py $capture --slot $Slot --seconds $Seconds --countdown 3 --output $csv
    py $analyze $csv --scenario $Scenario --output $json
    Write-Host "Saved: $csv"
    Write-Host "Saved: $json"
}

New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null

Write-Host "Cyclone 2 controller-physics capture" -ForegroundColor Green
Write-Host "Keep controller calibration, deadzones, connection mode, and remappers unchanged."
Write-Host "Use the real controller only. The script never injects input."

Invoke-Capture -Name "idle" -Seconds 20 -Scenario "idle" -Instructions @(
    "Place the controller on a stable surface.",
    "Do not touch either stick for the entire capture."
)

Invoke-Capture -Name "run-holds" -Seconds 45 -Scenario "hold" -Instructions @(
    "Push the left stick forward the way you normally would for running.",
    "Hold about 3 seconds, fully release about 1 second, repeat 8-10 times.",
    "Do not try to hit a specific percentage."
)

Invoke-Capture -Name "walk-holds" -Seconds 45 -Scenario "hold" -Instructions @(
    "Use the partial forward deflection you naturally use for walking.",
    "Hold about 3 seconds, fully release about 1 second, repeat 8-10 times."
)

Invoke-Capture -Name "press-release" -Seconds 30 -Scenario "press-release" -Instructions @(
    "Start from center, push forward promptly to a comfortable run deflection.",
    "Hold about 1 second, release completely, pause about 1 second, repeat."
)
$pressReleaseCsv = Join-Path $OutputDir "press-release.csv"
$openingJson = Join-Path $OutputDir "opening.json"
py $analyze $pressReleaseCsv --scenario opening --output $openingJson
Write-Host "Saved: $openingJson"

Invoke-Capture -Name "outer-sweep" -Seconds 25 -Scenario "sweep" -Instructions @(
    "Hold the left stick against the outer edge.",
    "Make 5-8 slow full circles in each direction without forcing the stick."
)

Invoke-Capture -Name "turns" -Seconds 30 -Scenario "turn" -Instructions @(
    "Repeat forward -> forward-right -> right and similar quarter turns.",
    "Include short steady holds between turns.",
    "Do not deliberately pull inward while turning."
)

Write-Host ""
Write-Host "Capture set complete." -ForegroundColor Green
Write-Host "Share the JSON reports and raw CSV files for tuning."
