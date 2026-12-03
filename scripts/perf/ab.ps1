# Matched-pair A/B benchmark (client CPU + wall clock). Run on a quiet machine:
#   .\scripts\perf\ab.ps1 -Scenario H8
# Optional overrides:
#   .\scripts\perf\ab.ps1 -Scenario L8 -AArgs "" -BArgs "--rate-limit 4G" -Criterion limiter-load
#   .\scripts\perf\ab.ps1 -Pairs 30 -SizeMiB 256 -Rounds 3 -Connections 8
param(
    [string]$A = "",
    [string]$B = "",
    [string]$AArgs = "",
    [string]$BArgs = "",
    [int]$Connections = 8,
    [int]$Pairs = 30,
    [int]$SizeMiB = 256,
    [int]$Rounds = 3,
    [string]$Scenario = "default",
    [ValidateSet("hot-path", "limiter-load")]
    [string]$Criterion = "hot-path",
    [double]$Timeout = 0
)

$ErrorActionPreference = "Continue"
$RepoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $A) { $A = Join-Path $RepoRoot "build\perf\base\flowget-cli.exe" }
if (-not $B) { $B = Join-Path $RepoRoot "build\windows-x64\cli\flowget-cli.exe" }

$Arguments = @(
    "$PSScriptRoot\ab.py",
    "--a", $A,
    "--b", $B,
    "--a-args=$AArgs",
    "--b-args=$BArgs",
    "--connections", $Connections,
    "--pairs", $Pairs,
    "--size-mib", $SizeMiB,
    "--rounds", $Rounds,
    "--scenario", $Scenario,
    "--criterion", $Criterion
)
if ($Timeout -gt 0) { $Arguments += @("--timeout", $Timeout) }

py @Arguments 2>&1
exit $LASTEXITCODE
