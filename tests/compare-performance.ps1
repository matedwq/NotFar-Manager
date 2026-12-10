param([Parameter(Mandatory=$true)][ValidateSet('x64','arm64')][string]$Architecture)
$ErrorActionPreference = 'Stop'
$baselineSha = 'e76b52b042a8891f9d8eed7fd79cdf68ad2ce8dc'
$candidate = (Get-Location).Path
$baseline = Join-Path $env:RUNNER_TEMP 'notfar-baseline'
$fixture = Join-Path $env:RUNNER_TEMP 'notfar-performance-fixture'
git worktree add --detach $baseline $baselineSha
if ($LASTEXITCODE) { throw 'Cannot check out baseline' }
Copy-Item (Join-Path $candidate 'tests/performance.cpp') (Join-Path $baseline 'tests/performance.cpp')
function Build-Performance([string]$root, [bool]$isBaseline, [bool]$noLtcg = $false) {
    $script = Join-Path $root 'perf-build.cmd'
    $body = (Get-Content (Join-Path $root 'build.cmd') -Raw).Replace('tests\files_test.cpp','tests\performance.cpp').Replace('files-test.exe','performance.exe')
    $body = [regex]::Replace($body, '(?m)^.*--resources[^\r\n]*\r?\n', '')
    if ($isBaseline) { $body = $body.Replace('/DUNICODE', '/DNOTFAR_PERF_BASELINE /DUNICODE') }
    if ($noLtcg) {
        $body = $body.Replace(' /GL','').Replace(' /LTCG','')
    }
    Set-Content $script -Value $body -Encoding ascii
    & $script $Architecture test | Out-Host
    if ($LASTEXITCODE) { throw "Performance build failed: $root" }
    $out = if ($Architecture -eq 'arm64') { 'build/arm64' } else { 'build' }
    return (Join-Path $root "$out/performance.exe")
}
function Get-PESections([string]$exe) {
    $bytes = [IO.File]::ReadAllBytes($exe)
    $pe = [BitConverter]::ToInt32($bytes,0x3c)
    $n = [BitConverter]::ToUInt16($bytes,$pe+6)
    $optional = [BitConverter]::ToUInt16($bytes,$pe+20)
    $offset = $pe + 24 + $optional
    $sections = [ordered]@{}
    for ($i=0; $i -lt $n; $i++) {
        $at = $offset + 40*$i
        $name = [Text.Encoding]::ASCII.GetString($bytes,$at,8).Trim([char]0)
        $sections[$name] = [ordered]@{virtual=[BitConverter]::ToUInt32($bytes,$at+8); raw=[BitConverter]::ToUInt32($bytes,$at+16)}
    }
    return [ordered]@{file_bytes=$bytes.Length; sections=$sections}
}
function Save-Variant([string]$benchmark, [string]$label) {
    $directory = Split-Path $benchmark
    $appName = if ($Architecture -eq 'arm64') { 'NotFar-Manager-ARM64.exe' } else { 'NotFar-Manager-x64.exe' }
    $saved = Join-Path $env:RUNNER_TEMP "notfar-$label-performance.exe"
    Copy-Item $benchmark $saved
    $script:peReports[$label] = Get-PESections (Join-Path $directory $appName)
    return $saved
}
$peReports = [ordered]@{}
$old = Save-Variant (Build-Performance $baseline $true) 'baseline'
$new = Save-Variant (Build-Performance $candidate $false) 'ltcg'
$alternate = Save-Variant (Build-Performance $candidate $false $true) 'no_ltcg'
& $new --prepare $fixture
if ($LASTEXITCODE) { throw 'Fixture generation failed' }
function Measure-Run([string]$exe) {
    $line = & $exe --measure $fixture
    if ($LASTEXITCODE) { throw "Measurement failed: $exe" }
    return ($line | ConvertFrom-Json)
}
$variants = [ordered]@{baseline=$old; ltcg=$new; no_ltcg=$alternate}
$samples = @{}
foreach ($key in $variants.Keys) {
    $null = Measure-Run $variants[$key]
    $samples[$key] = @()
}
$orders = @(
    ,@('baseline','ltcg','no_ltcg')
    ,@('ltcg','no_ltcg','baseline')
    ,@('no_ltcg','baseline','ltcg')
    ,@('no_ltcg','ltcg','baseline')
    ,@('baseline','no_ltcg','ltcg')
    ,@('ltcg','baseline','no_ltcg')
)
for ($i = 0; $i -lt 15; $i++) {
    foreach ($key in $orders[$i % $orders.Count]) {
        $samples[$key] += Measure-Run $variants[$key]
        Write-Host "Round $($i + 1) $key $($samples[$key][-1] | ConvertTo-Json -Compress)"
    }
    if (($samples.baseline[-1].local_matches -ne $samples.ltcg[-1].local_matches) -or
        ($samples.baseline[-1].local_matches -ne $samples.no_ltcg[-1].local_matches)) {
        throw 'Local filter result differs'
    }
}
$metrics = @('read_name_sort_ms','name_sort_only_ms','flat_size_sort_ms','synthetic_size_sort_ms','local_filter_ms','recursive_smaller_ms')
function Median($values) { return (@($values | Sort-Object))[7] }
$summary = foreach ($variant in @('ltcg','no_ltcg')) {
    foreach ($key in $metrics) {
        $a = Median ($samples.baseline | ForEach-Object { $_.$key })
        $b = Median ($samples[$variant] | ForEach-Object { $_.$key })
        $pct = 100 * ($b / $a - 1)
        $verdict = if ($pct -gt 10 -and ($b - $a) -gt 1) { 'REVIEW' } else { 'PASS' }
        [ordered]@{variant=$variant; metric=$key; baseline_ms=[math]::Round($a,3); candidate_ms=[math]::Round($b,3); delta_percent=[math]::Round($pct,2); verdict=$verdict}
    }
}
$report = [ordered]@{
    architecture=$Architecture; baseline=$baselineSha; candidate=(git rev-parse HEAD)
    method='Same machine and fixture; 15 balanced rounds per binary; 7 warm reads/name sorts per round; median; REVIEW if >10% and >1ms slower'
    flat_files=50000; nested_files=16000; synthetic_entries=2000000
    samples=$samples; summary=@($summary); pe=$peReports
    recursive_bigger_median_ms=@{ltcg=(Median ($samples.ltcg | ForEach-Object {$_.recursive_bigger_ms})); no_ltcg=(Median ($samples.no_ltcg | ForEach-Object {$_.recursive_bigger_ms}))}
}
$report | ConvertTo-Json -Depth 10 | Set-Content (Join-Path $candidate "performance-$Architecture.json") -Encoding utf8
foreach ($row in $summary) { Write-Host "PERF $($row.variant) $($row.metric): $($row.baseline_ms) -> $($row.candidate_ms) ms ($($row.delta_percent)%) $($row.verdict)" }
foreach ($key in $peReports.Keys) {
    Write-Host "PE $key $($peReports[$key] | ConvertTo-Json -Depth 6 -Compress)"
}

