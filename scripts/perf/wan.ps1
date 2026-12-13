# Home-network (WAN) comparison for the S7d table. This script is NOT part of the local loopback
# benchmark: it runs at home, against a real download source, and writes raw CSV under
# build\perf\out. Read docs/perf-wan.md first.
#
#   .\scripts\perf\wan.ps1 -Url "https://example.org/test.iso" -Connections 8 -Repetitions 10
#   .\scripts\perf\wan.ps1 -Url "https://example.org/test.iso" -Mode connections -AConnections 1
#       -BConnections 8 -Repetitions 10
#
# Mode "split" (default): A = --no-dynamic-split, B = the default (dynamic split on), same
# connection count. Mode "connections": same binary and default split on both sides; only
# --connections differs (default A=1, B=8). The order alternates every repetition (AB/BA), each run
# is timed with Stopwatch, and the file size plus SHA-256 are recorded so a content mismatch
# invalidates the pair.
param(
    [Parameter(Mandatory = $true)]
    [string]$Url,
    [int]$Connections = 8,
    [ValidateSet("split", "connections")]
    [string]$Mode = "split",
    [int]$AConnections = 1,
    [int]$BConnections = 8,
    [int]$Repetitions = 10,
    [string]$Cli = "",
    [string]$Out = "",
    [string]$WorkDir = ""
)

$ErrorActionPreference = "Stop"
# The CSV is data, not console output: numbers must be written the same way on a tr-TR machine as on
# an en-US one. `-f` and ToString() without an IFormatProvider use the current culture and wrote
# decimal commas in the 2026-12-08 run, shifting every column after wall_ms (tasks/lessons.md).
$Invariant = [System.Globalization.CultureInfo]::InvariantCulture
$RepoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $Cli) {
    # S7e: WAN numbers must come from the Release build; there is no Debug fallback.
    $Cli = Join-Path $RepoRoot "build\windows-x64-release\cli\flowget-cli.exe"
}
if (-not $Out) { $Out = Join-Path $RepoRoot "build\perf\out\WAN.csv" }
if (-not $WorkDir) { $WorkDir = Join-Path $RepoRoot "build\perf\wan" }

if (-not (Test-Path $Cli)) { throw "missing CLI: $Cli (build windows-x64 first)" }
if ($Repetitions -lt 10) { throw "use at least 10 repetitions (pre-registered minimum)" }
$sideConnections = @{ A = $Connections; B = $Connections }
$sideSplit = @{ A = $false; B = $true }
if ($Mode -eq "connections") {
    if ($AConnections -lt 1 -or $AConnections -gt 64 -or $BConnections -lt 1 -or $BConnections -gt 64) {
        throw "AConnections and BConnections must be within 1-64"
    }
    # Same binary, same default splitter; only the connection count differs.
    $sideConnections = @{ A = $AConnections; B = $BConnections }
    $sideSplit = @{ A = $true; B = $true }
}
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Out) | Out-Null
New-Item -ItemType Directory -Force -Path $WorkDir | Out-Null

if (-not (Test-Path $Out)) {
    "timestamp,repetition,order,side,split,connections,wall_ms,bytes,sha256,sha256_ok,exit_code" |
        Set-Content -Path $Out -Encoding utf8
}

function Invoke-FlowGet {
    param([string]$Output, [bool]$Split, [int]$Concurrency)
    $arguments = @("get", $Url, "-o", $Output, "--connections", $Concurrency)
    if (-not $Split) { $arguments += "--no-dynamic-split" }
    foreach ($path in @($Output, "$Output.flowget", "$Output.flowget.tmp")) {
        Remove-Item -Force -ErrorAction SilentlyContinue -Path $path
    }
    # The CLI writes progress to stderr. Under ErrorActionPreference=Stop Windows PowerShell turns a
    # native command's stderr into a terminating NativeCommandError (tasks/lessons.md, 2026-12-08),
    # so this one call runs with Continue and the exit code is read from the command itself.
    $previousPreference = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    $watch = [System.Diagnostics.Stopwatch]::StartNew()
    & $Cli @arguments 2>&1 | Out-Null
    $exit = $LASTEXITCODE
    $watch.Stop()
    $ErrorActionPreference = $previousPreference
    $bytes = 0
    $sha = ""
    if (Test-Path $Output) {
        $bytes = (Get-Item $Output).Length
        if ($exit -eq 0) { $sha = (Get-FileHash -Algorithm SHA256 -Path $Output).Hash }
    }
    [pscustomobject]@{
        WallMs = [math]::Round($watch.Elapsed.TotalMilliseconds, 3)
        Bytes  = $bytes
        Sha256 = $sha
        Exit   = $exit
    }
}

$pairs = @()
Write-Host ("mode {0}: A connections={1} split={2}; B connections={3} split={4}" -f
    $Mode, $sideConnections.A, [int]$sideSplit.A, $sideConnections.B, [int]$sideSplit.B)
for ($i = 1; $i -le $Repetitions; $i++) {
    $order = if ($i % 2 -eq 1) { "AB" } else { "BA" }
    $a = $null
    $b = $null
    if ($order -eq "AB") {
        $a = Invoke-FlowGet -Output (Join-Path $WorkDir "a.bin") -Split $sideSplit.A -Concurrency $sideConnections.A
        $b = Invoke-FlowGet -Output (Join-Path $WorkDir "b.bin") -Split $sideSplit.B -Concurrency $sideConnections.B
    } else {
        $b = Invoke-FlowGet -Output (Join-Path $WorkDir "b.bin") -Split $sideSplit.B -Concurrency $sideConnections.B
        $a = Invoke-FlowGet -Output (Join-Path $WorkDir "a.bin") -Split $sideSplit.A -Concurrency $sideConnections.A
    }
    $same = ($a.Sha256 -ne "") -and ($a.Sha256 -eq $b.Sha256) -and ($a.Bytes -eq $b.Bytes)
    $stamp = (Get-Date).ToString("yyyy-MM-ddTHH:mm:ss", $Invariant)
    foreach ($side in @(
            @{ Name = "A"; Split = [int]$sideSplit.A; Concurrency = $sideConnections.A; Result = $a },
            @{ Name = "B"; Split = [int]$sideSplit.B; Concurrency = $sideConnections.B; Result = $b })) {
        $result = $side.Result
        $row = @(
            $stamp,
            [string]$i,
            $order,
            $side.Name,
            [string]$side.Split,
            [string]$side.Concurrency,
            $result.WallMs.ToString("F3", $Invariant),
            [string]$result.Bytes,
            $result.Sha256,
            [string][int]$same,
            [string]$result.Exit
        )
        ($row -join ",") | Add-Content -Path $Out -Encoding utf8
    }
    if ($same) {
        $ratio = [math]::Round($b.WallMs / $a.WallMs, 4)
        Write-Host ("pair {0}/{1} [{2}] A={3} ms B={4} ms ratio={5} (hash OK)" -f
            $i, $Repetitions, $order, $a.WallMs, $b.WallMs, $ratio)
    } else {
        Write-Warning ("pair {0}/{1} [{2}] hash/size mismatch or failed run; pair is invalid" -f
            $i, $Repetitions, $order)
    }
    Remove-Item -Force -ErrorAction SilentlyContinue -Path (Join-Path $WorkDir "a.bin"),
        (Join-Path $WorkDir "b.bin")
}

Write-Host "raw rows: $Out"
Write-Host "same network only: do not compare a school run with a home run."
