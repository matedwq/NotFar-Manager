param([Parameter(Mandatory=$true)][ValidateSet('x64','arm64')][string]$Architecture)
$ErrorActionPreference = 'Stop'
$baselineSha = 'e76b52b042a8891f9d8eed7fd79cdf68ad2ce8dc'
$candidate = (Get-Location).Path
$baseline = Join-Path $env:RUNNER_TEMP 'notfar-baseline'
$fixture = Join-Path $env:RUNNER_TEMP 'notfar-performance-fixture'
git worktree add --detach $baseline $baselineSha
if ($LASTEXITCODE) { throw 'Cannot check out baseline' }
Copy-Item (Join-Path $candidate 'tests/performance.cpp') (Join-Path $baseline 'tests/performance.cpp')
function Build-Performance([string]$root, [bool]$isBaseline) {
    $script = Join-Path $root 'perf-build.cmd'
    $body = (Get-Content (Join-Path $root 'build.cmd') -Raw).Replace('tests\files_test.cpp','tests\performance.cpp').Replace('files-test.exe','performance.exe')
    $body = [regex]::Replace($body, '(?m)^.*--resources[^\r\n]*\r?\n', '')
    if ($isBaseline) { $body = $body.Replace('/DUNICODE', '/DNOTFAR_PERF_BASELINE /DUNICODE') }
    Set-Content $script -Value $body -Encoding ascii
    & $script $Architecture test | Out-Host
    if ($LASTEXITCODE) { throw "Performance build failed: $root" }
    $out = if ($Architecture -eq 'arm64') { 'build/arm64' } else { 'build' }
    return (Join-Path $root "$out/performance.exe")
}
$old = Build-Performance $baseline $true
$new = Build-Performance $candidate $false
& $new --prepare $fixture
if ($LASTEXITCODE) { throw 'Fixture generation failed' }
function Measure-Run([string]$exe) {
    $line = & $exe --measure $fixture
    if ($LASTEXITCODE) { throw "Measurement failed: $exe" }
    return ($line | ConvertFrom-Json)
}
Write-Host 'Warmup: one run per binary'
$null = Measure-Run $old
$null = Measure-Run $new
$before = @()
$after = @()
for ($i = 0; $i -lt 5; $i++) {
    if ($i % 2 -eq 0) { $before += Measure-Run $old; $after += Measure-Run $new }
    else { $after += Measure-Run $new; $before += Measure-Run $old }
    if ($before[-1].local_matches -ne $after[-1].local_matches) { throw 'Local filter result differs' }
    Write-Host "Round $($i + 1): before=$($before[-1] | ConvertTo-Json -Compress) after=$($after[-1] | ConvertTo-Json -Compress)"
}
$metrics = @('read_name_sort_ms','flat_size_sort_ms','synthetic_size_sort_ms','local_filter_ms','recursive_smaller_ms')
function Median($values) { return (@($values | Sort-Object))[2] }
$summary = foreach ($key in $metrics) {
    $a = Median ($before | ForEach-Object { $_.$key })
    $b = Median ($after | ForEach-Object { $_.$key })
    $pct = 100 * ($b / $a - 1)
    $verdict = if ($pct -gt 10 -and ($b - $a) -gt 1) { 'REVIEW' } else { 'PASS' }
    [ordered]@{ metric=$key; baseline_ms=[math]::Round($a,3); candidate_ms=[math]::Round($b,3); delta_percent=[math]::Round($pct,2); verdict=$verdict }
}
$bigger = Median ($after | ForEach-Object { $_.recursive_bigger_ms })
$report = [ordered]@{
    architecture=$Architecture; baseline=$baselineSha; candidate=(git rev-parse HEAD)
    method='Same runner and fixture; one warmup, five alternating measured rounds; median; REVIEW if >10% and >1ms slower'
    flat_files=50000; nested_files=16000; synthetic_entries=2000000
    before=$before; after=$after; summary=@($summary); recursive_bigger_median_ms=$bigger
}
$report | ConvertTo-Json -Depth 8 | Set-Content (Join-Path $candidate "performance-$Architecture.json") -Encoding utf8
foreach ($row in $summary) { Write-Host "PERF $($row.metric): $($row.baseline_ms) -> $($row.candidate_ms) ms ($($row.delta_percent)%) $($row.verdict)" }
Write-Host "PERF recursive_bigger_ms: $bigger ms (new feature)"
