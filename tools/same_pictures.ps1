# Same pictures as a reference build, to the byte: with a capture replayed by
# sj3d_source, no game, no window shown. Give the folder of the reference (its own
# shaders beside its build) and a .sj3d capture. -Frames 200 lets what watches the picture
# act before the one that is compared; for that, compare builds that both have it.
#   .\tools\same_pictures.ps1 -Reference build\reference-0.5.19 -Capture <file.sj3d>
param([Parameter(Mandatory)][string]$Reference, [Parameter(Mandatory)][string]$Capture,
      [string]$Current = (Split-Path $PSScriptRoot -Parent), [string]$Out = (Join-Path ([IO.Path]::GetTempPath()) 'same_pictures'),
      [int]$Frames = 4)
$ErrorActionPreference = 'Stop'
# One of ours already running would feed the engine instead, or be fed by the source.
$others = Get-Process -Name 'sj3d_*' -ErrorAction SilentlyContinue
if ($others) { throw "already running: $(($others | ForEach-Object { "$($_.Name) ($($_.Id))" }) -join ', ')" }
New-Item -ItemType Directory -Force $Out | Out-Null
Add-Type -AssemblyName System.Drawing
# Two pictures alike because nothing came would be no proof.
function Test-Blank([string]$png) {
    $image = [System.Drawing.Bitmap]::new($png)
    try {
        $first = $image.GetPixel(0, 0).ToArgb()
        foreach ($i in 1..40) { foreach ($k in 1..40) {
            if ($image.GetPixel([int]($i * ($image.Width - 1) / 41), [int]($k * ($image.Height - 1) / 41)).ToArgb() -ne $first) { return $false }
        } }
        $true
    } finally { $image.Dispose() }
}
$ways = [ordered]@{
    'one view, relief from the depth' = @{ source = @(); engine = @() }
    'two views, framed by the game'   = @{ source = @('-emulatestereo'); engine = @() }
    'two whole views'                 = @{ source = @('-emulatestereo', '--whole-views'); engine = @() }
    'two views in one eye each'       = @{ source = @(); engine = @('--side-by-side') }
}
function Get-Pictures([string]$root, [string]$name, $way) {
    $bin = Join-Path (Resolve-Path $root) 'build\Release'
    $png = Join-Path $Out "$name.png"
    # Seen first, then shown: a source that has stopped gives the engine nothing.
    $source = Start-Process (Join-Path $bin 'sj3d_source.exe') -WorkingDirectory (Resolve-Path $root) -WindowStyle Hidden -PassThru `
        -ArgumentList (@('--warp', '--fps', '10', '--seconds', '60', '--replay', "`"$Capture`"") + $way.source)
    try {
        $engine = Start-Process (Join-Path $bin 'sj3d_engine.exe') -WorkingDirectory (Resolve-Path $root) -WindowStyle Hidden -PassThru -Wait `
            -RedirectStandardOutput "$png.log" -ArgumentList (@('--session', 'sj3d_source.exe', '--signal', 'anaglyph', '--warp',
                '--test-session', '--wait', '15', '--frames', "$Frames", '--dump', "`"$png`"") + $way.engine)
        if ($engine.ExitCode -ne 0) { throw "$name`: the engine ended with $($engine.ExitCode), see $png.log" }
        if (-not (Test-Path $png)) { throw "$name`: no picture, see $png.log" }
        if (Test-Blank $png) { throw "$name`: a picture of one colour: $png" }
    } finally { if (-not $source.HasExited) { Stop-Process -Id $source.Id -Force } }
    (Get-FileHash $png).Hash
}
$wrong = 0
foreach ($what in $ways.Keys) {
    $key = $what -replace '[^a-z]', '_'
    Remove-Item (Join-Path $Out "$key-*") -ErrorAction SilentlyContinue
    $before = Get-Pictures $Reference "$key-before" $ways[$what]
    $after = Get-Pictures $Current "$key-after" $ways[$what]
    if ($before -ne $after) { ++$wrong }
    '{0,-36} {1} {2} {3}' -f $what, $before.Substring(0, 12), $after.Substring(0, 12), $(if ($before -eq $after) { 'same' } else { 'DIFFERENT' })
}
exit $wrong
