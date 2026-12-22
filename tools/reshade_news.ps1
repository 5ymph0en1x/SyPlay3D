# Says whether ReShade has a newer version than the one shipped here. Reads the list of
# versions on GitHub, downloads nothing, and never fails: a release can be made offline.
$ErrorActionPreference = 'Stop'
$source = Get-Content -Raw -LiteralPath (Join-Path (Split-Path $PSScriptRoot) 'src\launcher\ReShadeNews.cs')
$shipped = [version][regex]::Match($source, 'Shipped="(\d+\.\d+\.\d+)"').Groups[1].Value
try {
    $tags = Invoke-RestMethod -Uri 'https://api.github.com/repos/crosire/reshade/tags?per_page=30' -UserAgent 'ReShade-version-check' -TimeoutSec 10
    $latest = $tags.name | Where-Object { $_ -match '^v\d+\.\d+\.\d+$' } |
        ForEach-Object { [version]$_.Substring(1) } | Sort-Object -Descending | Select-Object -First 1
    if (!$latest) { throw 'not a list of versions' }
    if ($latest -gt $shipped) {
        Write-Warning "ReShade $latest is out, and this release ships $shipped. Get the full add-on build from https://reshade.me/, then see docs/BUILDING.md."
    } else { "ReShade $shipped is the latest version." }
} catch { Write-Warning "No answer about ReShade's versions ($($_.Exception.Message)). This release ships $shipped." }
