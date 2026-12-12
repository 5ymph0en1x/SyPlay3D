# Only files in this list enter the beta. No client data or ReShade.
param([switch]$SkipBuild)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$bin = Join-Path $root 'build\Release'
if (-not $SkipBuild) {
    & (Join-Path $root 'build.ps1') -Config Release
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}
$files = [ordered]@{
    'SyPlay3D.exe' = "$bin\SyPlay3D.exe"
    'README.txt' = "$root\docs\beta\README.txt"
    'NOTICES.txt' = "$root\docs\beta\NOTICES.txt"
    'runtime/sj3d_engine.exe' = "$bin\sj3d_engine.exe"
    'runtime/sj3d_source.exe' = "$bin\sj3d_source.exe"
    'runtime/SyPlay3D.addon64' = "$bin\sylc_jeux3d.addon64"
    'runtime/profiles/Cyberpunk2077.ini' = "$root\profiles\Cyberpunk2077.ini"
}
foreach ($shader in 'colour','interface','markers','pack','relief','scene') {
    $files["runtime/shaders/$shader.hlsl"] = "$root\shaders\$shader.hlsl"
}
foreach ($file in $files.Values) {
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing $file" }
    $bytes = [IO.File]::ReadAllBytes($file)
    foreach ($enc in [Text.Encoding]::ASCII,[Text.Encoding]::Unicode) {
        $text = $enc.GetString($bytes)
        if ($text.Contains($root) -or $text.Contains($env:USERPROFILE)) { throw "Private path in $file" }
    }
}
$out = Join-Path $root 'out'
[IO.Directory]::CreateDirectory($out) | Out-Null
$version = 'SyPlay3D-0.1.0-beta.1-win64'
$dir = Join-Path $root ("build\validation café " + [Guid]::NewGuid().ToString('N'))
[IO.Directory]::CreateDirectory($dir) | Out-Null
$zip = Join-Path $dir "$version.zip"
$archive = [IO.Compression.ZipFile]::Open($zip,'Create')
try {
    foreach ($item in $files.GetEnumerator()) {
        [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive,$item.Value,
            ('SyPlay 3D/' + $item.Key),'Optimal') | Out-Null
    }
} finally { $archive.Dispose() }
[IO.Compression.ZipFile]::ExtractToDirectory($zip,$dir)
$unpacked = Join-Path $dir 'SyPlay 3D'
foreach ($item in $files.GetEnumerator()) {
    if ((Get-FileHash -LiteralPath (Join-Path $unpacked $item.Key)).Hash -ne
        (Get-FileHash -LiteralPath $item.Value).Hash) { throw "Bad copy of $($item.Key)" }
}
# This test binary is deliberately outside the archive.
Copy-Item -LiteralPath "$bin\SyPlayTests.exe" -Destination $unpacked
& "$unpacked\SyPlayTests.exe" --integration --preview
if ($LASTEXITCODE) { throw "Extracted package failed validation" }
Copy-Item -LiteralPath "$unpacked\runtime\launcher-en.png" -Destination "$out\SyPlay3D-en.png"
Copy-Item -LiteralPath $zip -Destination $out
$hash = (Get-FileHash -LiteralPath "$out\$version.zip" -Algorithm SHA256).Hash
"$hash  $version.zip" | Set-Content -LiteralPath "$out\$version.zip.sha256" -Encoding ascii
"Verified $($files.Count) files in $out\$version.zip"
"SHA-256 $hash"
