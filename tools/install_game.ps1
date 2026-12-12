# Puts the capture into a game's folder, or takes it out.
#
#   pwsh -NoProfile -File tools\install_game.ps1 -Game <folder of the game's .exe>
#   pwsh -NoProfile -File tools\install_game.ps1 -Game <folder> -Remove
#
# Files are only added, never replaced: it stops if the game already has a
# dxgi.dll or a ReShade of its own. What was added is listed, with its hash, in
# sylc_jeux3d_installed.json; only that, and what ReShade wrote next to it, is
# taken out.
param(
    [Parameter(Mandatory)][string]$Game,
    [switch]$Remove
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$Game = (Resolve-Path -LiteralPath $Game).Path
$list = Join-Path $Game 'sylc_jeux3d_installed.json'
$born = 'ReShade.log', 'ReShadePreset.ini'   # what ReShade creates by itself
function Get-Hash([string]$path) { (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash }

# files: what was added and its hash. before: what ReShade had already left there.
$known = @{}
$before = @()
if (Test-Path -LiteralPath $list) {
    $saved = Get-Content -LiteralPath $list -Raw | ConvertFrom-Json
    if ($saved -isnot [array] -and $saved.PSObject.Properties['files']) {
        $before = @($saved.before)
        $saved = $saved.files
    }
    foreach ($entry in $saved) { $known[$entry.name] = $entry.hash }
}
# Still the file that was added? ReShade rewrites its own settings.
function Test-Ours([string]$name) {
    $path = Join-Path $Game $name
    $known.ContainsKey($name) -and
        ($name -eq 'ReShade.ini' -or (Get-Hash $path) -eq $known[$name])
}

if ($Remove) {
    if (-not $known.Count) { throw "Nothing of ours in $Game" }
    $hook = Join-Path $Game 'dxgi.dll'
    $foreign = (Test-Path -LiteralPath $hook) -and -not (Test-Ours 'dxgi.dll')
    foreach ($name in @($known.Keys)) {
        $path = Join-Path $Game $name
        if (-not (Test-Path -LiteralPath $path)) { continue }
        if (-not (Test-Ours $name) -or ($foreign -and $name -eq 'ReShade.ini')) {
            Write-Warning "$name is no longer the file that was added: left there"
            continue
        }
        Remove-Item -LiteralPath $path
        "removed  $name"
    }
    if (-not $foreign) {
        foreach ($name in $born | Where-Object { $_ -notin $before }) {
            $path = Join-Path $Game $name
            if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path; "removed  $name" }
        }
    }
    Remove-Item -LiteralPath $list
    exit 0
}

if (-not (Get-ChildItem -LiteralPath $Game -Filter *.exe)) { throw "No game in $Game" }
$settings = @'
[ADDON]
DisabledAddons=Generic Depth,Effect Runtime Sync

[GENERAL]
NoReloadOnInit=1

[OVERLAY]
TutorialProgress=4

[SJ3D]
Bridge=main
'@
$files = [ordered]@{
    'dxgi.dll'            = Join-Path $root 'third_party\reshade\ReShade64.dll'
    'sylc_jeux3d.addon64' = Join-Path $root 'build\Release\sylc_jeux3d.addon64'
    'ReShade.ini'         = $null       # $settings
}
# Everything is checked before anything is written.
foreach ($name in $files.Keys) {
    if ($files[$name] -and -not (Test-Path -LiteralPath $files[$name])) {
        throw "Missing: $($files[$name])"
    }
    if ((Test-Path -LiteralPath (Join-Path $Game $name)) -and -not (Test-Ours $name)) {
        throw "$name is already in the game's folder and is not ours: nothing was done"
    }
}
foreach ($name in 'd3d11.dll', 'd3d12.dll', 'dxgi.ini') {
    if (Test-Path -LiteralPath (Join-Path $Game $name)) {
        throw "$name is there: another tool already hooks this game, nothing was done"
    }
}
foreach ($name in $files.Keys) {
    $path = Join-Path $Game $name
    if (-not (Test-Path -LiteralPath $path)) { continue }
    # A game that runs holds its files: better said now than halfway.
    try { [IO.File]::Open($path, 'Open', 'ReadWrite', 'None').Close() }
    catch { throw "$name is in use: close the game first, nothing was done" }
}
if (-not $known.Count) {
    $before = @($born | Where-Object { Test-Path -LiteralPath (Join-Path $Game $_) })
}
# The list first: whatever happens next, -Remove knows what to look for.
$hashes = [ordered]@{}
foreach ($name in $files.Keys) {
    $path = Join-Path $Game $name
    $hashes[$name] = if ($files[$name]) { Get-Hash $files[$name] } else { '' }
}
[pscustomobject]@{
    files  = @($hashes.Keys | ForEach-Object { [pscustomobject]@{ name = $_; hash = $hashes[$_] } })
    before = $before
} | ConvertTo-Json -Depth 3 | Set-Content -LiteralPath $list
foreach ($name in $files.Keys) {
    $path = Join-Path $Game $name
    if ($files[$name]) { Copy-Item -LiteralPath $files[$name] -Destination $path }
    # The player's own ReShade settings are kept from one version to the next.
    elseif (-not (Test-Path -LiteralPath $path)) { Set-Content -LiteralPath $path -Value $settings }
    "added    $name"
}
