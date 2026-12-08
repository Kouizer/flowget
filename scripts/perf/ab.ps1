# Matched-pair A/B and scaling benchmark (wall clock + client CPU cycles). Run on a quiet machine:
#   .\scripts\perf\ab.ps1 -Scenario H8
# Optional overrides:
#   .\scripts\perf\ab.ps1 -Scenario L8 -AArgs "" -BArgs "--rate-limit 4G" -Criterion limiter-load
#   .\scripts\perf\ab.ps1 -Pairs 30 -SizeMiB 256 -Rounds 3 -Connections 8
#
# S7d:
#   .\scripts\perf\ab.ps1 -Scenario HA -Levels 1,2,4,8,16 -Runs 30 -SizeMiB 64 -Rates 2M `
#       -Criterion scaling
#   .\scripts\perf\ab.ps1 -Scenario HB -AArgs "--no-dynamic-split" -SizeMiB 32 `
#       -Rates 400K,4M,4M,4M,4M,4M,4M,4M -Criterion split-gain -CheckSplit
#   .\scripts\perf\ab.ps1 -Scenario HC -AArgs "--no-dynamic-split" -SizeMiB 32 -Rates 2M `
#       -Criterion split-no-harm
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
    [ValidateSet("hot-path", "limiter-load", "scaling", "split-gain", "split-no-harm")]
    [string]$Criterion = "hot-path",
    [string]$Levels = "",
    [int]$Runs = 30,
    [string]$Rates = "",
    [switch]$CheckSplit,
    [int]$PlannedRequests = 0,
    [int]$DropBAfter = 0,
    [double]$Timeout = 0
)

$ErrorActionPreference = "Continue"
$RepoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
# S7e: measurements always use Release binaries; the Debug build is never the default side.
if (-not $A) { $A = Join-Path $RepoRoot "build\perf\base\flowget-cli-300264d-release.exe" }
if (-not $B) { $B = Join-Path $RepoRoot "build\windows-x64-release\cli\flowget-cli.exe" }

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
if ($Levels) { $Arguments += @("--levels", $Levels, "--runs", $Runs) }
if ($Rates) { $Arguments += @("--rates", $Rates) }
if ($CheckSplit) { $Arguments += "--check-split" }
if ($PlannedRequests -gt 0) { $Arguments += @("--planned-requests", $PlannedRequests) }
if ($DropBAfter -gt 0) { $Arguments += @("--drop-b-after", $DropBAfter) }
if ($Timeout -gt 0) { $Arguments += @("--timeout", $Timeout) }

py @Arguments 2>&1
exit $LASTEXITCODE
