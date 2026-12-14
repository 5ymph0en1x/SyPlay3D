# Off-screen only. Embed the actual test renders for a portable comparison.
param([switch]$Nvidia)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$bench = Join-Path $root 'build\Release\sj3d_framegen.exe'
$out = Join-Path $root 'build\FrameGen'
if ($Nvidia) { $out = Join-Path $out 'NVIDIA' }
$sets = [ordered]@{}
foreach ($key in 'object','pan') {
    $folder = if ($key -eq 'object') { $out } else { Join-Path $out 'pan' }
    $options = @('--out', $folder)
    if ($Nvidia) { $options += '--nvidia' }
    if ($key -eq 'pan') { $options += '--pan' }
    $log = & $bench @options
    $log
    if ($LASTEXITCODE) { throw "FrameGen benchmark failed for $key" }
    $data = [ordered]@{}
    foreach ($name in 'a','b','middle','reference','left','right') {
        $bytes = [IO.File]::ReadAllBytes((Join-Path $folder "$name.png"))
        $data[$name] = 'data:image/png;base64,' + [Convert]::ToBase64String($bytes)
    }
    $sets[$key] = $data
}
$template = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'framegen_lab.html')
if ($Nvidia) { $template = $template.Replace('WARP','NVIDIA Optical Flow 5.0') }
$page = $template.Replace('/*RENDERS*/{}',($sets | ConvertTo-Json -Depth 3 -Compress))
$report = Join-Path $out 'SyPlay-FrameGen.html'
[IO.File]::WriteAllText($report,$page)
$report
